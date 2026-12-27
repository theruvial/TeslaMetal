use super::*;
use std::ffi::CStr;
unsafe fn open(data: &[u8], name: &str, stage: u32) -> *mut Lib {
    let mut err = [0; 1024];
    let lib = tvk_m2v_open(data.as_ptr(), data.len(), err.as_mut_ptr());
    assert!(!lib.is_null(), "{:?}", CStr::from_ptr(err.as_ptr()));
    assert_eq!(tvk_m2v_count(lib), 1);
    let f = &*tvk_m2v_function(lib, 0);
    assert_eq!(CStr::from_ptr(f.name).to_str().unwrap(), name);
    assert_eq!(f.stage, stage);
    assert!(tvk_m2v_function(lib, 1).is_null());
    lib
}
fn render(v: &str, f: &str) {
    unsafe {
        let file = |name: &str| std::fs::read(format!("../../../metal/tests/{name}.air")).unwrap();
        let vertex = open(&file(v), &format!("{v}_v"), 1);
        let fragment = open(&file(f), &format!("{f}_f"), 2);
        let mut desc = Render {
            color: 70,
            depth: if v == "cube" { 252 } else { 0 },
            ..Default::default()
        };
        desc.attrs[0] = [31, 0, 0];
        desc.attrs[1] = [31, 16, 0];
        desc.layouts[0] = [32, 1, 1];
        let mut err = [0; 1024];
        let p = tvk_m2v_render(vertex, 0, fragment, 0, &desc, err.as_mut_ptr());
        tvk_m2v_close(vertex);
        tvk_m2v_close(fragment);
        assert!(!p.is_null(), "{:?}", CStr::from_ptr(err.as_ptr()));
        let o = &*tvk_m2v_output(p);
        assert_eq!(*o.vertex.words, 0x07230203);
        assert_eq!(*o.fragment.words, 0x07230203);
        assert_eq!(o.nvb, 1);
        assert_eq!(o.nva, 2);
        if v == "cube" {
            assert_eq!(o.npush, 1);
            assert_eq!(*o.push, [1, 0, 8, 1, 1, 16, 64]);
        }
        if f == "texture" {
            assert_eq!(o.nbinding, 2);
            assert_eq!(*o.bindings, [1, 0, 2, 15, 16, u32::MAX]);
            assert_eq!(*o.bindings.add(1), [1, 2, 0, 16, 16, u32::MAX]);
            assert_eq!(o.npush, 3);
        }
        tvk_m2v_free(p);
    }
}
#[test]
fn triangle_translates() {
    render("flat", "color")
}
#[test]
fn cube_translates() {
    render("cube", "color")
}
#[test]
fn texture_translates() {
    render("flat", "texture")
}
#[test]
fn malformed_input_returns_an_error() {
    unsafe {
        for n in [0, 1, 4, usize::MAX] {
            let mut err = [0; 1024];
            assert!(tvk_m2v_open(b"MTLB".as_ptr(), n, err.as_mut_ptr()).is_null());
            assert_ne!(err[0], 0);
        }
    }
}

#[test]
fn kernel_translates() {
    unsafe {
        let data = std::fs::read("../../../metal/tests/fill.air").unwrap();
        let kernel = open(&data, "fill_k", 3);
        let mut err = [0; 1024];
        let p = tvk_m2v_compute(kernel, 0, err.as_mut_ptr());
        tvk_m2v_close(kernel);
        assert!(!p.is_null(), "{:?}", CStr::from_ptr(err.as_ptr()));
        let o = &*tvk_m2v_output(p);
        assert_eq!(*o.compute.words, 0x07230203);
        assert!(o.nspec >= 3);
        tvk_m2v_free(p);
    }
}

/// Translate flat.metal, whose two attributes are float4, with attribute 0 read
/// from `format` (a MTLVertexFormat number).
fn flat_with_vertex_format(format: u32) -> std::result::Result<(), String> {
    unsafe {
        let file = |name: &str| std::fs::read(format!("../../../metal/tests/{name}.air")).unwrap();
        let vertex = open(&file("flat"), "flat_v", 1);
        let fragment = open(&file("color"), "color_f", 2);
        let mut desc = Render {
            color: 70,
            ..Default::default()
        };
        desc.attrs[0] = [format, 0, 0];
        desc.attrs[1] = [31, 16, 0];
        desc.layouts[0] = [32, 1, 1];
        let mut err = [0; 1024];
        let p = tvk_m2v_render(vertex, 0, fragment, 0, &desc, err.as_mut_ptr());
        tvk_m2v_close(vertex);
        tvk_m2v_close(fragment);
        if p.is_null() {
            return Err(CStr::from_ptr(err.as_ptr()).to_string_lossy().into_owned());
        }
        tvk_m2v_free(p);
        Ok(())
    }
}

#[test]
fn every_metal_format_the_driver_can_fetch_feeds_a_float_attribute() {
    // 1..=31 are the 8, 16 bit, half and float formats, 40..=53 the packed,
    // BGRA and single-component ones. 43 and 44 are not Metal values.
    for format in (1..=31).chain(40..=42).chain(45..=53) {
        let got = flat_with_vertex_format(format);
        // Three-component 8 and 16 bit integers into float would need scaled
        // forms the driver has no entry for, or vertex pulling: still refused.
        if [2, 5, 14, 17].contains(&format) {
            assert!(got.is_err(), "MTLVertexFormat {format}");
        } else if let Err(why) = got {
            panic!("MTLVertexFormat {format}: {why}");
        }
    }
}

#[test]
fn a_32_bit_integer_format_is_still_refused_for_a_float_attribute() {
    for format in 32..=39 {
        assert!(flat_with_vertex_format(format).is_err(), "{format}");
    }
}
