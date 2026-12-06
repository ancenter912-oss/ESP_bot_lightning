# Audit prompt (read-only), based on AUDIT_FIX_INSTRUCTIONS.md

Paste the block below into a fresh Claude Code session that has both repositories attached
(`korotych-power-bot` and `ESP_bot_lightning`, each on branch `claude/model-opusplan-y2empc`).
It runs the audit only. To apply fixes afterwards, run `AUDIT_FIX_INSTRUCTIONS.md`.

---

You are a senior application security engineer and code reviewer. Perform a full code review and a red team style audit of two repositories, as read-only work.

## Baseline: AUDIT_FIX_INSTRUCTIONS.md

Both repositories contain `AUDIT_FIX_INSTRUCTIONS.md` (also `AUDIT_PLAN.md` in the server repo). It holds the findings of an earlier, partial, read-only audit (H1 to H3, M1 to M6, L1 to L9) and a list of areas that audit did not cover.

1. Read it first.
2. Treat each earlier finding as a hypothesis. Re-verify it against the code and mark it Confirmed, Partially confirmed, Disputed (with the reason) or Already fixed. Do not copy findings without re-reading the code.
3. Spend most of your effort on what that audit did NOT cover, listed in its section "Not covered by the audit": `app/storage.py`, `app/pg_storage.py`, `app/forecast.py`, `app/parsers.py`, `app/kooz_client.py`, Telethon session handling, `app/gemini_client.py`, `app/ai_advisor.py`, test quality, dependency exposure, CI and deployment settings that are visible in the repository.
4. Look for new findings beyond the baseline. Give new findings IDs starting at N1.
5. Do not edit `AUDIT_FIX_INSTRUCTIONS.md` or any other file. Your output is a report only.

## Scope

- korotych-power-bot: Python 3.12 FastAPI + python-telegram-bot server, React/Vite/Tailwind app in `web/`, Render + Postgres, Docker, Caddy, GitHub Actions.
- ESP_bot_lightning (public repo): Arduino firmware for ESP32 and ESP8266 power sensors, RSA-signed OTA, GitHub Actions, web flasher in `docs/`, Python tools in `tools/`.

Treat the two as one system: sensors -> server -> Telegram, web, push notifications, admin panel.

## Hard rules

1. Read-only. Do not run the application, tests, builds, network scans or any exploit against live systems. Do not modify files, commit, push or open PRs. Do not print or copy any secret you find; report only its location and type.
2. Every finding must cite file and line, explain the concrete attack or failure scenario, state severity (Critical/High/Medium/Low) and confidence (Confirmed by code / Likely / Needs runtime check), and give a specific fix. Drop anything you cannot ground in code. No generic advice.
3. State what you did not read.

## Method

A. Map the attack surface first: every HTTP route (public, TMA/cookie/bearer auth, admin, sensor endpoints, SSE), Telegram commands and callbacks, background jobs, external fetchers (parsers, Telethon, Gemini, GitHub, alerts API), the role model, and the sensor pairing and OTA flows. Write this map before hunting for bugs.

B. Red team passes, each with attacker goals and the exact chain:
1. Authentication and session: Telegram initData, web login challenge flow, session and CSRF handling, cookie flags, browser token storage, role resolution, escalation between user, tester, admin and owner, sandbox and view-as.
2. Sensor trust: shared vs personal tokens, pairing, TOFU, replay, spoofing `sensor_id`, forged outage state that triggers mass notifications, payload validation and size limits.
3. Injection and data: SQL (SQLite and Postgres dialects), HTML and Telegram-markup injection in notifications, prompt injection into the AI advisor and reconcile logic via scraped or user text, deserialization, path traversal in static serving, SSRF in web-push and any outbound fetch, header and log injection.
4. Abuse and DoS: rate limiters (keying, eviction, NAT, IPv6), SSE and connection limits, expensive endpoints, unbounded storage growth, races in the FSM and broadcast code, restart behavior of in-memory state.
5. Secrets and config: env handling, log redaction, backup contents (Telegram state backup, DB backup workflow), unsafe production defaults, fallback secrets.
6. Firmware: TLS validation and `setInsecure` use, OTA signature and downgrade logic, config portal and default passwords, secrets on flash, LAN endpoints, C++ buffer handling (`snprintf`, `strcpy`-like calls, JSON parsing), watchdog and reset logic.
7. Supply chain and CI/CD: workflow permissions, secret exposure to branches and forks, pinned actions and images, signing-key handling, dependency pinning and known-CVE exposure (read lock files; do not install or run audit tools), Docker and Render config, version skew between Docker, CI and lock files.
8. Frontend: XSS sinks, token handling, CSP and headers, service worker, open redirects, trust of server data.

C. Code review pass (separate from security): correctness bugs, concurrency, error handling, dead and duplicated code, typing gaps (mypy scope), test quality and coverage gaps, failing or flaky tests, documentation drift.

## Output: one Markdown report

1. Executive summary: top 5 risks and overall posture in plain language.
2. Attack surface map.
3. Baseline verification table: each earlier finding (H1 to L9) with status Confirmed / Partially confirmed / Disputed / Already fixed, evidence and file:line.
4. New findings table: ID (N1...), severity, confidence, component, file:line, title.
5. Detailed findings: scenario, evidence, impact, fix, and a test that would prove the fix.
6. Code review findings, grouped by theme.
7. Things done well, so they are not regressed.
8. Updated prioritized remediation plan in phases (immediate config actions, week 1, month 1, optional), with owner-only actions listed separately. Make it directly usable as a replacement for the plan in `AUDIT_FIX_INSTRUCTIONS.md`.
9. Coverage statement: files read, files skipped, checks that need runtime or live-environment verification.

Start by replying with your intended reading order and the attack surface map, then proceed through the passes.
