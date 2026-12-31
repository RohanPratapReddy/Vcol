//! What may be asked of the user's LibreOffice and ffmpeg in formulas (.dmp/design/addon-office-ffmpeg.md section 3). Both stay behind the locks of utils/addons/work.c;
//! these checks come first, so that nothing but a name of a function, or one filter with plain options, ever reaches them. No free text of filters, no command line, also not for the owner.
#![forbid(unsafe_code)]
use crate::words::printable;
use crate::{invalid, Result};

/// Functions of Calc that reach out of the sheet: the network, files, other programs, or what the computer knows about itself.
const CALC_NEVER: &[&str] = &["WEBSERVICE", "FILTERXML", "HYPERLINK", "INDIRECT", "DDE", "INFO", "CELL", "OFFSET", "ENCODEURL", "STYLE", "CURRENT", "SHEET", "SHEETS", "ROW", "COLUMN", "FORMULA", "ISFORMULA", "RAND", "RANDBETWEEN", "NOW", "TODAY", "RAND.NV", "RANDBETWEEN.NV", "RANDARRAY"];

/// A function of Calc by its fixed English name: capitals, digits, dots, `_`. -> the same in capitals.
pub fn calc_name(name: &str) -> Result<String> {
    let up = name.to_ascii_uppercase();
    let good = (1..=64).contains(&up.len()) && up.as_bytes()[0].is_ascii_alphabetic() && up.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'_');
    if !good { return invalid(format!("'{}' is no name of a function of LibreOffice Calc", printable(name, 40))); }
    // files write some of them with the name of their maker: COM.MICROSOFT.WEBSERVICE, ORG.LIBREOFFICE.RAND.NV
    let never = CALC_NEVER.contains(&up.as_str()) || up.match_indices('.').any(|(k, _)| CALC_NEVER.contains(&&up[k + 1..]));
    if never { return invalid(format!("OFFICE.{up} is not offered: it looks beyond the values it is given, or gives another value each time")); }
    Ok(up)
}

/// Filters that touch nothing but the picture or the sound they are given. Built from the documentation of ffmpeg's filters; a new filter is not on it until somebody looks at it.
const FILTERS: &[&str] = &[
    "hue", "eq", "scale", "crop", "rotate", "hflip", "vflip", "transpose", "negate", "gblur", "boxblur", "unsharp", "colorchannelmixer", "colorbalance", "colorlevels", "vignette",
    "edgedetect", "pad", "format", "hqdn3d", "median", "smartblur", "sobel", "prewitt", "lenscorrection", "chromashift", "huesaturation", "colortemperature", "monochrome", "exposure",
    "volume", "atempo", "highpass", "lowpass", "bandpass", "aecho", "areverse", "afade", "dynaudnorm", "loudnorm", "equalizer", "bass", "treble", "silenceremove", "aresample",
];
/// Options that name files or addresses, whatever the filter.
fn option_never(k: &str) -> bool { let k = k.to_ascii_lowercase(); k.contains("file") || k.contains("url") || k.contains("path") || k == "psfile" }

/// One filter with its options ("s=0.5:h=90") -> the text for -vf/-af. Keys are names, values numbers or plain words; nothing that ffmpeg would read as a second filter, a file or an expression with quotes.
pub fn ffmpeg_filter(name: &str, options: &str) -> Result<String> {
    let n = name.to_ascii_lowercase();
    if !FILTERS.contains(&n.as_str()) { return invalid(format!("the filter '{}' is not offered: only those that touch nothing but the picture or sound ({})", printable(name, 40), FILTERS.join(", "))); }
    let mut parts = Vec::new();
    if !options.trim().is_empty() {
        for p in options.split(':') {
            let (k, v) = p.split_once('=').ok_or_else(|| crate::Refusal::Invalid(format!("'{}': options are written key=value:key=value", printable(p, 40))))?;
            let (k, v) = (k.trim(), v.trim());
            if k.is_empty() || k.len() > 32 || !k.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_') { return invalid(format!("'{}' is no name of an option", printable(k, 40))); }
            if option_never(k) { return invalid(format!("the option '{k}' names a file or an address, and is not offered")); }
            if v.is_empty() || v.len() > 64 || !v.bytes().all(|b| b.is_ascii_alphanumeric() || b".+-_*/()#".contains(&b)) { return invalid(format!("'{}': a value is a number or a plain word", printable(v, 40))); }
            parts.push(format!("{k}={v}"));
        }
    }
    if parts.len() > 16 { return invalid("more than 16 options"); }
    Ok(if parts.is_empty() { n } else { format!("{n}={}", parts.join(":")) })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn calc() {
        assert_eq!(calc_name("euroconvert").unwrap(), "EUROCONVERT");
        assert_eq!(calc_name("NORM.DIST").unwrap(), "NORM.DIST");
        for bad in ["WEBSERVICE", "com.microsoft.webservice", "ORG.LIBREOFFICE.RAND.NV", "COM.MICROSOFT.RANDARRAY", "indirect", "A;B", "", "1X", "X(Y)", "A B"] { assert!(calc_name(bad).is_err(), "{bad}"); }
    }
    #[test]
    fn filters() {
        assert_eq!(ffmpeg_filter("hue", "s=0.5").unwrap(), "hue=s=0.5");
        assert_eq!(ffmpeg_filter("HFLIP", "").unwrap(), "hflip");
        for (n, o) in [("movie", "filename=x"), ("hue", "s=0.5,movie"), ("hue", "s='1'"), ("curves", "psfile=/etc/passwd"), ("hue", "s=0.5;x"), ("scale", "w=1[a]"), ("drawtext", "text=x"), ("lut3d", "file=x")] {
            assert!(ffmpeg_filter(n, o).is_err(), "{n} {o}");
        }
    }
}
