# Audit remediation: single-file instructions for Claude Code

**Как использовать (RU):** положите этот файл в корень рабочей папки или любого из репозиториев, откройте сессию Claude Code, где подключены оба репозитория (`korotych-power-bot` и `ESP_bot_lightning`), и напишите: `Read AUDIT_FIX_INSTRUCTIONS.md and execute it.` Каждый репозиторий работает на своей отдельной ветке. Если у вас один репозиторий с двумя ветками, см. раздел "Branch layout".

---

## 0. Role and context

You are fixing the findings of a read-only security and code-quality audit of two repositories:

- **Server repo** `korotych-power-bot`: Python 3.12, FastAPI, python-telegram-bot, Vite/React/Tailwind app in `web/`, deployed on Render with Postgres, Docker.
- **Firmware repo** `ESP_bot_lightning`: Arduino firmware for ESP32 and ESP8266 power sensors, RSA-signed OTA, GitHub Actions workflows, web flasher in `docs/`, Python tools in `tools/`. This repository is **public**.

The audit was done by reading code only. Nothing was run. **Treat every finding as a hypothesis**: re-read the cited code, reproduce with a failing test where practical, then fix. If a finding is wrong or already mitigated, skip it and record why. Do not invent problems or make changes outside this document.

## 1. Branch layout

- Each repository has its own working branch assigned to the session (check with `git branch --show-current`). Commit and push only to that branch in each repository.
- If instead you have **one repository with two branches**, treat the two branches as the server track and the firmware track: apply Phase 1, 3 and server items on the server branch, Phase 2 items on the firmware branch, and say so in your first reply.
- Never push to `main`, never force-push, never open a pull request unless the user asks.

## 2. Ground rules

1. Work in phase order. One finding per commit with a clear message. Add or update tests for every fix.
2. Run checks before finishing each phase and report real output.
   - Server repo root: `ruff check .`, `mypy`, `PYTHONPATH=. pytest -q`.
   - `web/`: `npm ci`, `npm run typecheck`, `npm test`, `npm run build`.
   - Firmware: no local compiler. Run `python -m py_compile` and the tools' `--self-test` where they exist. State that compiled firmware correctness is verified only by CI.
3. Two tests are known to fail on clean `main` in the server repo: `test_runtime_backup_restores_gav_and_announces_missed_schedule_change` and `test_kooz_drives_gav_and_broadcasts_once`. Fix them or mark xfail with a reason. Never skip, disable or weaken a test just to get green.
4. Field safety: protocol changes need a compatibility window; deployed sensors must stay OTA-updatable and the OTA signature scheme must keep working.
5. Secrets: never print, log or commit real tokens, keys, `.env` files or passwords. Phase 0 items are manual operations in Render and GitHub: do not attempt them, list them for the owner.
6. Keep changes minimal and in the existing style. No unrelated refactors, renames or dependency upgrades unless a finding requires it.
7. Do not mention any model name in commits, code or docs. Follow the session's commit attribution rules.
8. Before starting, reply with a short plan listing findings you dispute or that need an owner decision, then begin Phase 1.

## 3. Findings and work plan

Severity: H high, M medium, L low. Check each box only for verified work.

### Phase 0. Manual owner actions (do not attempt; list them in the final report)

- [ ] P0.1 Set `SENSOR_REQUIRE_PERSONAL_TOKEN=true` in Render and in `render.yaml` (you may change `render.yaml`). (H2)
- [ ] P0.2 Confirm `WEB_SESSION_SECRET` is set in Render and differs from `BOT_TOKEN`. (M3)
- [ ] P0.3 Rotate `SENSOR_PUSH_TOKEN`; re-pair or re-key sensors. (H2)
- [ ] P0.4 Firmware repo: restore branch protection on `main` and the `ota-signing` environment with required reviewers; keep `OTA_SIGNING_KEY` and `PORTAL_PASSWORD` in it. (M5)
- [ ] P0.5 Replace the full-access `RENDER_API_KEY` used by `.github/workflows/db-backup.yml` with the narrowest scope Render allows. (M5)

### Phase 1. Server security (server repo)

- [ ] **H1 Web login device-code phishing.** Files: `api/auth.py` (`create_webauth_challenge`, `poll_webauth_challenge`), `app/commands.py` (`_accept_webauth_start`, `_handle_webauth_cb`), `api/routes_v1.py`, `app/repos/web_auth.py`, the web login UI.
  - Problem: an attacker creates a challenge, sees the confirmation code on their own page, and sends the victim a `t.me/<bot>?start=webauth_...` link plus that code. The bot shows the victim the same code (derived from `challenge_id`), so comparing codes protects nothing. After the victim presses "confirm", the attacker polls `/auth/web/poll` and receives the victim's session. For owner or admin this is full takeover. The initiator's `client_ip` is stored but not shown.
  - Fix: reverse the flow. The bot shows a one-time code and the user types it on the website; the code must not be derivable by whoever created the challenge. Show initiator IP, coarse location and User-Agent in the bot message. Shorten challenge TTL. Require a second confirmation for owner, admin and tester roles.
  - Test: a challenge created by an attacker and confirmed by a victim must not give the attacker a session.
- [ ] **M1 Session token exposure and missing headers.** Files: `api/routes_v1.py` (`auth_tma`), `web/src/lib/api.ts` (sessionStorage, around line 43), `api/app.py` (`_spa_file_response`), `Caddyfile`.
  - Stop returning the raw session token in JSON and keeping it in `sessionStorage` wherever the HttpOnly cookie works; keep it only where the cookie is unavailable (document why).
  - Add CSP (with `frame-ancestors` for Telegram), HSTS, Referrer-Policy and Permissions-Policy to SPA responses. No `dangerouslySetInnerHTML` was found, keep it that way.
- [ ] **M2 Rate limiter.** Files: `app/models.py` (`SlidingWindowRateLimiter`), `app/webhook.py` (`check_meter_auth`, `check_personal_token`).
  - `is_blocked(ip)` runs before the token is verified, so sensors behind a shared NAT are locked out by one attacker. Verify the token first, or block only on failed attempts.
  - Group IPv6 by /64. Replace O(n) `_prune` on every call and FIFO eviction at `max_keys` (floodable) with expiry-based eviction.
- [ ] **M3 Session secret.** File: `app/config.py` (`derive_web_session_secret`). Fail at startup in production when `WEB_SESSION_SECRET` is empty (today it falls back to a value derived from `BOT_TOKEN`). Use separate derived keys per purpose (sessions, household codes in `app/household.py`).
- [ ] **H2 Sensor credentials.** Files: `app/webhook.py`, `app/repos/sensors.py` (`verify_or_adopt_personal_token`, TOFU), `app/household_iot.py`, `app/config.py` (`sensor_require_personal_token`, default false).
  - One shared `SENSOR_PUSH_TOKEN` is delivered to every paired sensor and stored in plaintext on the board. With the default config, a sensor without a "seen" personal key authenticates with the shared token, and the first presented personal key is adopted (TOFU), so anyone holding the shared token can take over a `sensor_id`.
  - Fix: remove TOFU adoption; issue the personal key only during approved pairing; use the shared token only for `/api/sensor/pair`; require the personal key for `/api/meter` and `/api/sensor-log`; default `sensor_require_personal_token` to true. Provide a migration path for existing sensors without a key (admin re-key or forced re-pair) and log or alert on rejections.
- [ ] **L6** `app/webhook.py` `handle_meter`: validate and cap `payload["events"]` before `sync_meter_events`.

### Phase 2. Firmware security (firmware repo)

- [ ] **H3 Portal password.** Files: `esp32/light_sensor_esp32_opto/light_sensor_esp32_opto.ino` (`DEFAULT_PORTAL_PASSWORD`, `portalPassword`), `esp8266/light_sensor_esp8266_opto/light_sensor_esp8266_opto.ino`, `.github/workflows/build-esp32.yml`.
  - `adminadmin` is the public fallback password. On ESP32, CI appends the `PORTAL_PASSWORD` secret to `secrets.h` and publishes binaries to the public repo, so one shared password is extractable from every board's firmware. Through the portal an attacker can repoint the sensor's server URL and token.
  - Fix: remove the default and the shared compiled-in password; derive a unique per-board password (chip id plus a secret not present in the binary, or a random value shown on first boot or Serial); reject known-weak passwords; open the portal only after a physical action or for a limited time.
- [ ] **L8** LAN `/status` endpoint in both sketches is unauthenticated and exposes the sensor id and counters; require auth or trim it. `/diag` is already protected.
- [ ] **M6 OTA design.** GitHub OTA uses `setInsecure()` by design, backed by RSA-signed images where the version is part of the signed message. Residual risks: update denial by a MITM, a single key with no revocation. Document the decision, add a failed-OTA counter to telemetry, write a signing-key rotation and revocation procedure, and consider support for a second public key (`ota_pubkey.h`, `tools/ota_keys.py`).
- [ ] Consider ESP32 flash or NVS encryption for the stored village token and sensor secret.

### Phase 3. Hardening and quality

- [ ] **M4** Bind sandbox and view-as-user state to the session instead of the user id in process memory (`app/runtime.py`: `user_view_uids`, `admin_sandbox_uids`; `app/admin_ui.py`). Persist or log staff invite creation and use (`create_admin_invite`, `create_tester_invite`). Review whether `/debug/send` in `api/routes_admin_extra.py` needs to be open to the tester role.
- [ ] **M5** Align versions: one Python version across `Dockerfile` (3.12), CI (3.13), lock files (compiled for 3.11) and mypy (3.11); one Node version across `Dockerfile` (22) and CI (20). Pin base images by digest. Review GitHub Actions permissions in both repos.
- [ ] **L1** `pyproject.toml`: mypy covers only `api` and `app/repos`. Extend it, starting with `app/webhook.py`, `app/commands.py`, `app/owner_backup.py`.
- [ ] **L2** Fix or xfail the two known failing tests. Split oversized files only where it reduces risk.
- [ ] **L3** Add a public `clean_sensor_id` in the storage layer and stop calling `st._clean_sensor_id` from `app/webhook.py` and `app/household_iot.py`.
- [ ] **L5** `render.yaml`: replace `VAPID_SUBJECT=mailto:admin@korotych.local` with a reachable address or URL.
- [ ] **L7** Make SSE slot limits harder to exhaust (per-user cap for authenticated clients).
- [ ] **L9** Remove stale notes: `HANDOFF.md` and `PLAN.md` (old branch names, Windows paths).
- [ ] Run `pip-audit` and `npm audit` and address real results.

### Phase 4. Optional

- [ ] Move rate limiters, invites and SSE state to shared storage if more than one worker or instance is ever needed.

## 4. Known positives, do not regress

HMAC verification of Telegram initData; constant-time token comparison; sessions stored as HMAC hashes; admin routes guarded by `require_admin_write` or `require_staff`; web-push endpoint SSRF validation in `app/webpush.py`; parameterized SQL (f-strings only interpolate whitelisted constants); non-root container; hashed lock files; RSA-signed OTA verified before activation; `/diag` behind a Bearer secret.

## 5. Not covered by the audit (review before closing)

`app/storage.py`, `app/pg_storage.py`, `app/forecast.py`, `app/parsers.py`, `app/kooz_client.py`, Telethon session handling, `app/gemini_client.py` and `app/ai_advisor.py` (only the untrusted-data wrapper was checked), test quality, dependency CVEs, live Render, Cloudflare and GitHub settings, and all dynamic testing.

## 6. Final deliverables

1. Commits on each repository's assigned branch, with tests.
2. This file updated: tick boxes only for verified work and add a one-line note for every skipped or disputed finding.
3. A final report containing: what changed per repository; real output of ruff, mypy, pytest, npm and any self-tests; what is unverified (especially firmware, which only CI compiles); and the manual steps the owner must perform (Phase 0, token rotation, environment variables, re-pairing sensors).
