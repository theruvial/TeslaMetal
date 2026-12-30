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
    render_targets(v, f, None)
}
#[test]
fn sparse_color_attachments_preserve_slot_seven() {
    render_targets("flat", "color", Some([70, 0, 0, 0, 0, 0, 0, 80]))
}
fn render_targets(v: &str, f: &str, formats: Option<[u32; 8]>) {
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
        let p = if let Some(formats) = formats {
            let mut compile = |slots: &[u32; 8]| tvk_m2v_render_targets(
                vertex, 0, ptr::null(), 0, fragment, 0, ptr::null(), 0,
                &desc, slots, err.as_mut_ptr(),
            );
            let mut bad = formats;
            bad[7] = u32::MAX;
            assert!(compile(&bad).is_null());
            compile(&formats)
        } else {
            tvk_m2v_render(vertex, 0, fragment, 0, &desc, err.as_mut_ptr())
        };
        if f == "texture" && formats.is_none() {
            assert!(!p.is_null());
            let alt = tvk_m2v_normalized(p, vertex, 0, ptr::null(), 0, fragment, 0,
                ptr::null(), 0, &desc, ptr::null(), err.as_mut_ptr());
            assert!(!alt.is_null(), "normalized variant missing");
            let fast = &*tvk_m2v_output(alt);
            assert!(fast.fragment.bytes < (*tvk_m2v_output(p)).fragment.bytes);
            assert_eq!(heap_indices(&fast.fragment), [(0, Some(0)), (2, Some(1))]);
            let again = tvk_m2v_render(vertex, 0, fragment, 0, &desc, err.as_mut_ptr());
            assert!(!again.is_null());
            assert_eq!((*tvk_m2v_output(again)).fragment.bytes, (*tvk_m2v_output(p)).fragment.bytes);
            tvk_m2v_free(again);
            tvk_m2v_free(alt);
        }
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
            // Tesla has no extended-range format. Decoding one after every sample made this
            // shader 872 bytes and a full-screen draw five times slower (2026-12-30).
            let words = std::slice::from_raw_parts(o.fragment.words, o.fragment.bytes / 4);
            for constant in [65536f32.to_bits(), (-65536f32).to_bits()] {
                assert!(!words.contains(&constant), "extended-range decode in a plain sample");
            }
            assert_eq!(o.nbinding, 2);
            assert_eq!(*o.bindings, [1, 0, 2, 15, 16, u32::MAX]);
            assert_eq!(*o.bindings.add(1), [1, 2, 0, 16, 16, u32::MAX]);
            assert_eq!(o.npush, 3);
            // Tesla names textures at compile time: both descriptor indices must be constants,
            // texture 0 and sampler 1 (`tesla_heap_index`, and imageSlot/samplerSlot in Sampler.h).
            assert_eq!(heap_indices(&o.fragment), [(0, Some(0)), (2, Some(1))]);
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
fn normalized_texture_is_smaller_and_does_not_change_the_pixel_fallback() {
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
fn kernel_samples_a_texture_with_a_runtime_sampler() {
    unsafe {
        let data = std::fs::read("../../../metal/tests/fetch.air").unwrap();
        let kernel = open(&data, "fetch_k", 3);
        let mut err = [0; 1024];
        let p = tvk_m2v_compute(kernel, 0, err.as_mut_ptr());
        tvk_m2v_close(kernel);
        assert!(!p.is_null(), "{:?}", CStr::from_ptr(err.as_ptr()));
        let o = &*tvk_m2v_output(p);
        let bindings = std::slice::from_raw_parts(o.bindings, o.nbinding);
        assert!(bindings.contains(&[1, 0, 2, 15, 32, u32::MAX]));
        assert!(bindings.contains(&[1, 2, 0, 16, 32, u32::MAX]));
        tvk_m2v_free(p);
    }
}
#[test]
fn write_only_image_uses_four_storage_descriptors() {
    unsafe {
        let data = std::fs::read("../../../metal/tests/paint.air").unwrap();
        let kernel = open(&data, "paint_k", 3);
        let mut err = [0; 1024];
        let p = tvk_m2v_compute(kernel, 0, err.as_mut_ptr());
        tvk_m2v_close(kernel);
        assert!(!p.is_null(), "{:?}", CStr::from_ptr(err.as_ptr()));
        let o = &*tvk_m2v_output(p);
        assert_eq!(o.nbinding, 1);
        assert_eq!(*o.bindings, [1, 1, 3, 4, 32, u32::MAX]);
        assert!(std::slice::from_raw_parts(o.push, o.npush).iter().any(|f| f[3] == 15));
        tvk_m2v_free(p);
    }
}
#[test]
fn kernel_translates() {
    unsafe {
        let data = std::fs::read("../../../metal/tests/fill.air").unwrap();
        let kernel = open(&data, "fill_k", 3);
        let mut err = [0; 1024];
        let bad = tvk_m2v_compute_constants(kernel, 0, ptr::null(), 1, ptr::null_mut(), err.as_mut_ptr());
        assert!(bad.is_null());
        let mut limits = [0; 3];
        let p = tvk_m2v_compute_constants(kernel, 0, ptr::null(), 0, &mut limits, err.as_mut_ptr());
        assert_eq!(limits, [512, 32, 0]);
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

#[test]
fn alpha_only_target_translates() {
    render_targets("flat", "color", Some([1, 0, 0, 0, 0, 0, 0, 0]))
}

/// Every access into a descriptor array of set 1: its binding, and its index if constant.
unsafe fn heap_indices(m: &Module) -> Vec<(u32, Option<u32>)> {
    let words = std::slice::from_raw_parts(m.words, m.bytes / 4);
    let (mut set1, mut binding, mut constant, mut inserted) = (
        Vec::new(),
        std::collections::HashMap::new(),
        std::collections::HashMap::<u32, u32>::new(),
        std::collections::HashMap::<u32, u32>::new(),
    );
    let mut out = Vec::new();
    let mut at = 5;
    while at < words.len() {
        let n = (words[at] >> 16) as usize;
        let w = &words[at..at + n];
        match w[0] & 65535 {
            71 if w[2] == 34 && w[3] == 1 => set1.push(w[1]),
            71 if w[2] == 33 => {
                binding.insert(w[1], w[3]);
            }
            43 if n == 4 => {
                constant.insert(w[2], w[3]);
            }
            // The ID is the pushed pair with its low word replaced: follow the word back out.
            82 if n == 6 && w[5] == 0 => {
                inserted.insert(w[2], w[3]);
            }
            81 if n == 5 && w[4] == 0 => {
                if let Some(c) = inserted.get(&w[3]).and_then(|v| constant.get(v)).copied() {
                    constant.insert(w[2], c);
                }
            }
            65 | 66 if set1.contains(&w[3]) => {
                out.push((binding[&w[3]], constant.get(&w[4]).copied()))
            }
            _ => {}
        }
        at += n;
    }
    out
}
