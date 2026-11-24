use std::ptr;
use worklets_rust_runtime::*;
fn decode(bytes: &[u8], encoding: u32) -> String {
    unsafe {
        let text = worklets_rust_text_decode(bytes.as_ptr(), bytes.len(), encoding);
        assert!(!text.is_null());
        let out =
            std::slice::from_raw_parts(worklets_rust_text_data(text), worklets_rust_text_len(text))
                .to_vec();
        worklets_rust_text_release(text);
        String::from_utf8(out).expect("all decoder output is valid UTF8")
    }
}
#[test]
fn malformed_utf8_maximal_subparts_and_bom_preserved() {
    assert_eq!(decode(&[0xf0, 0x90, 0x80], 1), "�");
    assert_eq!(decode(&[0xed, 0xa0, 0x80], 1), "���");
    assert_eq!(decode(&[0xe2, 0x82, b'a'], 1), "�a");
    assert_eq!(decode(&[0xf4, 0x90, 0x80, 0x80], 1), "����");
    assert_eq!(decode(&[0xef, 0xbb, 0xbf, 0], 1), "\u{feff}\0");
}
#[test]
fn utf16_surrogates_odd_bytes_and_bom() {
    assert_eq!(decode(&[0x00, 0xd8, 0x01], 2), "�");
    assert_eq!(decode(&[0xd8, 0x00, 0x01], 3), "�");
    assert_eq!(decode(&[0x00, 0xd8, b'a', 0], 2), "�a");
    assert_eq!(decode(&[0x3d, 0xd8, 0x00, 0xde], 2), "😀");
    assert_eq!(decode(&[0xd8, 0x3d, 0xde, 0x00], 3), "😀");
    assert_eq!(decode(&[0x00, 0xdc, 0x00, 0xd8], 2), "��");
    assert_eq!(decode(&[0xff, 0xfe, 0, 0], 2), "\u{feff}\0");
    assert_eq!(decode(&[1], 3), "�");
}
#[test]
fn windows1252_control_holes_and_c1_mapping() {
    assert_eq!(
        decode(&[0x80, 0x81, 0x8d, 0x8f, 0x90, 0x9d, 0x9f, 0xff], 4),
        "€\u{81}\u{8d}\u{8f}\u{90}\u{9d}Ÿÿ"
    );
    let all = (0..=255).collect::<Vec<u8>>();
    assert_eq!(decode(&all, 4).chars().count(), 256);
}
#[test]
fn labels_normalization_and_foreign_lowercase() {
    unsafe {
        let bytes = b" \tUTF-8\r\n";
        let text = worklets_rust_text_normalize(bytes.as_ptr(), bytes.len(), None);
        let result =
            std::slice::from_raw_parts(worklets_rust_text_data(text), worklets_rust_text_len(text));
        assert_eq!(result, b"utf-8");
        assert_eq!(
            worklets_rust_text_is_utf8_label(result.as_ptr(), result.len()),
            1
        );
        assert_eq!(
            worklets_rust_text_is_windows1252_label(result.as_ptr(), result.len()),
            0
        );
        worklets_rust_text_release(text);
        assert_eq!(worklets_rust_text_is_utf8_label(b"UTF8".as_ptr(), 4), 0);
        assert_eq!(
            worklets_rust_text_is_windows1252_label(b"latin1".as_ptr(), 6),
            1
        );
        assert_eq!(worklets_rust_text_is_utf8_label(ptr::null(), 0), 1);
        unsafe extern "C" fn custom(byte: u8) -> u8 {
            if byte == 0xc0 { 0xe0 } else { byte }
        }
        let input = [0x0b, 0xc0, 0x0b];
        let text = worklets_rust_text_normalize(input.as_ptr(), input.len(), Some(custom));
        assert_eq!(
            std::slice::from_raw_parts(worklets_rust_text_data(text), worklets_rust_text_len(text)),
            [0x0b, 0xe0, 0x0b]
        );
        worklets_rust_text_release(text);
    }
}
#[test]
fn invalid_and_empty_ffi_inputs() {
    unsafe {
        assert!(worklets_rust_text_decode(ptr::null(), 1, 1).is_null());
        assert!(worklets_rust_text_decode(ptr::null(), 0, 0).is_null());
        assert!(worklets_rust_text_decode(ptr::null(), usize::MAX, 1).is_null());
        assert!(worklets_rust_text_normalize(ptr::null(), 1, None).is_null());
        assert_eq!(worklets_rust_text_is_utf8_label(ptr::null(), 1), 0);
        for encoding in 1..=4 {
            let text = worklets_rust_text_decode(ptr::null(), 0, encoding);
            assert!(!text.is_null());
            assert_eq!(worklets_rust_text_len(text), 0);
            worklets_rust_text_release(text);
        }
        worklets_rust_text_release(ptr::null_mut());
        assert_eq!(worklets_rust_text_len(ptr::null()), 0);
        assert!(worklets_rust_text_data(ptr::null()).is_null());
    }
}
