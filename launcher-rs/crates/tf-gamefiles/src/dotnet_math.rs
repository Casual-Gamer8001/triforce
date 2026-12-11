//! .NET's `Math.Clamp` and `float.ToString()` as the ported code meets them (not a C# file of the launcher: the runtime's
//! behaviour, written out). `Math.Clamp` throws when min > max where Rust's `clamp` panics, and lets NaN through.

use anyhow::Result;

use crate::error::argument;

/// `Math.Clamp(int, int, int)`: an ArgumentException "'min' cannot be greater than max." when min > max.
pub(crate) fn clamp_int(v: i32, min: i32, max: i32) -> Result<i32> {
    if min > max {
        return Err(argument(format!("'{min}' cannot be greater than {max}.")));
    }
    Ok(if v < min {
        min
    } else if v > max {
        max
    } else {
        v
    })
}

/// `Math.Clamp(float, float, float)`: as [`clamp_int`], the bounds written as .NET writes floats; NaN stays NaN.
pub(crate) fn clamp_float(v: f32, min: f32, max: f32) -> Result<f32> {
    if min > max {
        return Err(argument(format!("'{}' cannot be greater than {}.", float_string(min), float_string(max))));
    }
    Ok(clamp01(v, min, max))
}

/// `Math.Clamp` for bounds known to be in order (constants): no error to give.
#[inline]
pub(crate) fn clamp01(v: f32, min: f32, max: f32) -> f32 {
    if v < min {
        min
    } else if v > max {
        max
    } else {
        v
    }
}

/// `float.ToString()` (invariant): the shortest digits that read back, positional unless the exponent is past the
/// digits (at least 7) or under -4, then as "1.5E+07".
pub(crate) fn float_string(f: f32) -> String {
    if f.is_nan() {
        return "NaN".into();
    }
    if f.is_infinite() {
        return if f > 0.0 { "∞" } else { "-∞" }.into();
    }
    if f == 0.0 {
        return if f.is_sign_negative() { "-0" } else { "0" }.into();
    }
    let sign = if f < 0.0 { "-" } else { "" };
    let sci = format!("{:e}", f.abs());
    let (mantissa, exp) = sci.split_once('e').unwrap_or((&sci, "0"));
    let digits: String = mantissa.chars().filter(|c| *c != '.').collect();
    let exp: i32 = exp.parse().unwrap_or(0);
    let scale = exp + 1;
    if scale > (digits.len() as i32).max(7) || scale < -3 {
        let rest = &digits[1..];
        let dot = if rest.is_empty() { "" } else { "." };
        let esign = if exp < 0 { '-' } else { '+' };
        format!("{sign}{}{dot}{rest}E{esign}{:02}", &digits[..1], exp.abs())
    } else {
        format!("{sign}{}", f.abs())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn clamps_and_floats() {
        assert_eq!(clamp_int(5, 0, 3).unwrap(), 3);
        assert_eq!(clamp_int(-5, 0, 3).unwrap(), 0);
        assert_eq!(clamp_int(0, 0, -1).unwrap_err().to_string(), "'0' cannot be greater than -1.");
        assert!(clamp_float(f32::NAN, 0.0, 1.0).unwrap().is_nan());
        assert_eq!(clamp_float(2.0, 10.0, 0.5).unwrap_err().to_string(), "'10' cannot be greater than 0.5.");
        for (f, s) in [
            (1e7f32, "1E+07"),
            (1234567.0, "1234567"),
            (16777216.0, "16777216"),
            (0.0001, "0.0001"),
            (0.00001, "1E-05"),
            (1.5e-5, "1.5E-05"),
            (2.5, "2.5"),
            (-60.0, "-60"),
            (0.1, "0.1"),
            (3.4028235e38, "3.4028235E+38"),
        ] {
            assert_eq!(float_string(f), s, "{f}");
        }
    }
}
