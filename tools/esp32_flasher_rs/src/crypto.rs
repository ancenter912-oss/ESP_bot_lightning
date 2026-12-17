use rsa::pkcs1v15::{Signature, VerifyingKey};
use rsa::pkcs8::DecodePublicKey;
use rsa::signature::Verifier;
use rsa::RsaPublicKey;
use sha2::Sha256;

use crate::config::{Board, APP_OFFSET, ESP_IMAGE_MAGIC, IMAGE_CHIP_ID_OFFSET, MIN_FIRMWARE_BYTES};
use crate::i18n::{tr, trf, Key, Lang};

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum VerifyError {
    Image(String),
    Signature(String),
}

impl VerifyError {
    pub fn message(&self) -> &str {
        match self {
            VerifyError::Image(m) | VerifyError::Signature(m) => m,
        }
    }
}

pub struct Trust<'a> {
    pub public_key_pem: &'a str,
    pub allow_unsigned: bool,
}

pub fn image_chip_id(data: &[u8], header_offset: usize) -> Option<u16> {
    let start = header_offset.checked_add(IMAGE_CHIP_ID_OFFSET)?;
    let bytes = data.get(start..start.checked_add(2)?)?;
    Some(u16::from_le_bytes([bytes[0], bytes[1]]))
}

fn check_image_chip(
    data: &[u8],
    header_offset: usize,
    board: Board,
    lang: Lang,
) -> Result<(), VerifyError> {
    let found = image_chip_id(data, header_offset);
    if found == Some(board.chip_id()) {
        return Ok(());
    }
    let found = found.map_or_else(|| "?".to_string(), |id| id.to_string());
    Err(VerifyError::Image(trf(
        lang,
        Key::ImageWrongChip,
        &[
            ("offset", &format!("0x{header_offset:X}")),
            ("found", &found),
            ("board", board.label()),
            ("chip", board.chip_name()),
            ("expected", &board.chip_id().to_string()),
        ],
    )))
}

pub fn validate_image(
    data: &[u8],
    keep_config: bool,
    board: Board,
    lang: Lang,
) -> Result<(), VerifyError> {
    let min_size = if keep_config {
        MIN_FIRMWARE_BYTES
    } else {
        MIN_FIRMWARE_BYTES + APP_OFFSET
    };
    if data.len() < min_size {
        return Err(VerifyError::Image(trf(
            lang,
            Key::FwTooSmall,
            &[
                ("size", &data.len().to_string()),
                ("min_size", &min_size.to_string()),
            ],
        )));
    }
    if keep_config {
        if data.first() != Some(&ESP_IMAGE_MAGIC) {
            return Err(VerifyError::Image(tr(lang, Key::BadHeader)));
        }
        return check_image_chip(data, 0, board, lang);
    }
    for offset in [board.bootloader_offset(), APP_OFFSET] {
        if data.get(offset) != Some(&ESP_IMAGE_MAGIC) {
            return Err(VerifyError::Image(trf(
                lang,
                Key::BadMerged,
                &[("offset", &format!("0x{offset:X}"))],
            )));
        }
        check_image_chip(data, offset, board, lang)?;
    }
    Ok(())
}

pub fn verify_signature(
    app: &[u8],
    version: &str,
    signature: &[u8],
    public_key_pem: &str,
    lang: Lang,
) -> Result<(), VerifyError> {
    let key = RsaPublicKey::from_public_key_pem(public_key_pem.trim())
        .map_err(|_| VerifyError::Signature(tr(lang, Key::NoPubkey)))?;
    let signature = Signature::try_from(signature)
        .map_err(|_| VerifyError::Signature(tr(lang, Key::BadSignature)))?;
    let mut message = format!("{version}\n").into_bytes();
    message.extend_from_slice(app);
    VerifyingKey::<Sha256>::new(key)
        .verify(&message, &signature)
        .map_err(|_| VerifyError::Signature(tr(lang, Key::BadSignature)))
}

#[allow(clippy::too_many_arguments)]
pub fn verify_image_set(
    data: &[u8],
    app: &[u8],
    version: &str,
    signature: &[u8],
    keep_config: bool,
    board: Board,
    trust: &Trust<'_>,
    lang: Lang,
) -> Result<(), VerifyError> {
    validate_image(data, keep_config, board, lang)?;
    if trust.allow_unsigned {
        return Ok(());
    }
    if signature.is_empty() {
        return Err(VerifyError::Signature(tr(lang, Key::NoSigFile)));
    }
    verify_signature(app, version, signature, trust.public_key_pem, lang)?;
    let embedded = if keep_config {
        Some(data)
    } else {
        APP_OFFSET
            .checked_add(app.len())
            .and_then(|end| data.get(APP_OFFSET..end))
    };
    if app.is_empty() || embedded != Some(app) {
        return Err(VerifyError::Signature(tr(lang, Key::MergedUnsignedApp)));
    }
    Ok(())
}
