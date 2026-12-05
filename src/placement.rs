#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Rect {
    left: i32,
    top: i32,
    right: i32,
    bottom: i32,
}

#[no_mangle]
pub extern "C" fn bs_place(anchor: Rect, work: Rect, width: i32, height: i32, gap: i32) -> Rect {
    let width = width.min(work.right - work.left);
    let height = height.min(work.bottom - work.top);
    let center = anchor.left + (anchor.right - anchor.left) / 2;
    let left = (center - width / 2).clamp(work.left, work.right - width);
    let top = (anchor.top - height - gap).clamp(work.top, work.bottom - height);
    Rect {
        left,
        top,
        right: left + width,
        bottom: top + height,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn rect(left: i32, top: i32, right: i32, bottom: i32) -> Rect {
        Rect {
            left,
            top,
            right,
            bottom,
        }
    }
    #[test]
    fn centers_on_button_at_150_percent() {
        assert_eq!(
            bs_place(
                rect(1900, 2088, 1960, 2160),
                rect(0, 0, 3840, 2088),
                474,
                477,
                8
            ),
            rect(1693, 1603, 2167, 2080)
        );
    }
    #[test]
    fn clamps_on_secondary_monitors_left_and_above_primary() {
        assert_eq!(
            bs_place(
                rect(-2560, 1392, -2520, 1440),
                rect(-2560, 0, 0, 1392),
                316,
                318,
                8
            ),
            rect(-2560, 1066, -2244, 1384)
        );
        assert_eq!(
            bs_place(
                rect(2520, -48, 2560, 0),
                rect(0, -1440, 2560, -48),
                316,
                318,
                8
            ),
            rect(2244, -374, 2560, -56)
        );
    }
}
