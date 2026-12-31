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

// Visible functions, 2026-12-30: the sources are metal/tests/linked_*.ll.
unsafe fn many(name: &str) -> *mut Lib {
    let data = std::fs::read(format!("../../../metal/tests/{name}.air")).unwrap();
    let mut err = [0; 1024];
    let lib = tvk_m2v_open(data.as_ptr(), data.len(), err.as_mut_ptr());
    assert!(!lib.is_null(), "{:?}", CStr::from_ptr(err.as_ptr()));
    lib
}
unsafe fn index(lib: *const Lib, name: &str) -> usize {
    (0..tvk_m2v_count(lib))
        .find(|&i| CStr::from_ptr((*tvk_m2v_function(lib, i)).name).to_str() == Ok(name))
        .unwrap()
}
unsafe fn linked(lib: *const Lib, name: &str, constants: &[Constant]) -> Linked {
    Linked {
        lib,
        index: index(lib, name),
        constants: constants.as_ptr(),
        count: constants.len(),
        name: ptr::null(),
        specialized: 0,
        private_function: 0,
    }
}
unsafe fn kernel(name: &str, list: &[Linked]) -> std::result::Result<Vec<u32>, String> {
    let lib = many(name);
    let links = Links { list: list.as_ptr(), count: list.len() };
    let mut err = [0; 1024];
    let mut limits = [0; 3];
    let p = tvk_m2v_compute_linked(lib, 0, ptr::null(), 0, &links, &mut limits, err.as_mut_ptr());
    tvk_m2v_close(lib);
    if p.is_null() {
        return Err(CStr::from_ptr(err.as_ptr()).to_str().unwrap().into());
    }
    let c = &(*tvk_m2v_output(p)).compute;
    let words = std::slice::from_raw_parts(c.words, c.bytes / 4).to_vec();
    tvk_m2v_free(p);
    assert_eq!(words[0], 0x07230203);
    Ok(words)
}

#[test]
fn a_library_lists_visible_functions_as_visible() {
    unsafe {
        let lib = many("linked_library");
        assert_eq!(tvk_m2v_count(lib), 4);
        for i in 0..4 {
            assert_eq!((*tvk_m2v_function(lib, i)).stage, 5);
        }
        tvk_m2v_close(lib);
    }
}

#[test]
fn a_kernel_links_a_visible_function_and_what_that_one_calls() {
    unsafe {
        let lib = many("linked_library");
        let both = [linked(lib, "tvk_scale", &[]), linked(lib, "tvk_offset", &[])];
        let words = kernel("linked_kernel", &both).unwrap();
        // Both are inlined: one OpFunction is left.
        let mut at = 5;
        let mut functions = 0;
        while at < words.len() {
            functions += usize::from(words[at] & 0xffff == 54);
            at += (words[at] >> 16) as usize;
        }
        assert_eq!(functions, 1);
        tvk_m2v_close(lib);
    }
}

#[test]
fn a_missing_linked_function_is_an_error_that_names_it() {
    unsafe {
        let lib = many("linked_library");
        let why = kernel("linked_kernel", &[]).unwrap_err();
        assert!(why.contains("tvk_scale"), "{why}");
        let one = [linked(lib, "tvk_scale", &[])];
        let why = kernel("linked_kernel", &one).unwrap_err();
        assert!(why.contains("tvk_offset"), "{why}");
        tvk_m2v_close(lib);
    }
}

#[test]
fn a_linked_function_takes_its_own_function_constants() {
    unsafe {
        let lib = many("linked_library");
        let compile = |value: u32| {
            let bytes = value.to_le_bytes();
            let c = [Constant { name: ptr::null(), bytes: bytes.as_ptr(), index: 0, ty: 33, size: 4 }];
            kernel("linked_times", &[linked(lib, "tvk_times", &c)]).unwrap()
        };
        let (five, nine) = (compile(12345), compile(54321));
        assert!(five.contains(&12345) && nine.contains(&54321));
        let why = kernel("linked_times", &[linked(lib, "tvk_times", &[])]).unwrap_err();
        assert!(why.contains("tvk_times"), "{why}");
        tvk_m2v_close(lib);
    }
}

#[test]
fn a_specialized_name_is_the_name_that_links() {
    unsafe {
        let lib = many("linked_library");
        let mut scale = linked(lib, "tvk_offset", &[]);
        scale.name = c"tvk_scale".as_ptr();
        scale.specialized = 1;
        kernel("linked_kernel", &[scale]).unwrap();
        tvk_m2v_close(lib);
    }
}

#[test]
fn a_fragment_links_a_visible_function() {
    unsafe {
        let (lib, flat, frag) = (many("linked_library"), many("flat"), many("linked_fragment"));
        let list = [linked(lib, "tvk_tint", &[])];
        let links = Links { list: list.as_ptr(), count: 1 };
        let mut desc = Render { color: 70, ..Default::default() };
        desc.attrs[0] = [31, 0, 0];
        desc.attrs[1] = [31, 16, 0];
        desc.layouts[0] = [32, 1, 1];
        let formats = [70, 0, 0, 0, 0, 0, 0, 0];
        let mut err = [0; 1024];
        let mut make = |fl: *const Links| {
            tvk_m2v_render_linked(flat, 0, ptr::null(), 0, ptr::null(), frag, 0, ptr::null(), 0, fl,
                &desc, &formats, err.as_mut_ptr())
        };
        assert!(make(ptr::null()).is_null());
        let p = make(&links);
        assert!(!p.is_null(), "{:?}", CStr::from_ptr(err.as_ptr()));
        tvk_m2v_free(p);
        for l in [lib, flat, frag] {
            tvk_m2v_close(l);
        }
    }
}

#[test]
fn a_stage_function_cannot_be_linked() {
    unsafe {
        let flat = many("flat");
        let why = kernel("linked_kernel", &[linked(flat, "flat_v", &[])]).unwrap_err();
        assert!(why.contains("not a visible function"), "{why}");
        tvk_m2v_close(flat);
    }
}

use metal2vulkan::stitch::{Arg, Arg::Input, Arg::Node as Of};

/// A graph node: (function, arguments, nodes to call first).
type N<'a> = (&'a str, &'a [Arg], &'a [u32]);

/// Stitch `nodes` into one function `name` from every other visible function of `libs`.
unsafe fn stitched(libs: &[*mut Lib], name: &str, nodes: &[N], output: i64) -> std::result::Result<*mut Lib, String> {
    let mut functions = vec![];
    for &lib in libs {
        for i in 0..tvk_m2v_count(lib) {
            let f = &*tvk_m2v_function(lib, i);
            if f.stage == 5 && CStr::from_ptr(f.name).to_str() != Ok(name) {
                functions.push(StitchFn { lib, index: i });
            }
        }
    }
    let name = CString::new(name).unwrap();
    let names: Vec<CString> = nodes.iter().map(|n| CString::new(n.0).unwrap()).collect();
    let args: Vec<Vec<StitchArg>> = nodes
        .iter()
        .map(|n| {
            n.1.iter()
                .map(|a| match *a {
                    Input(index) => StitchArg { kind: 0, index },
                    Of(index) => StitchArg { kind: 1, index },
                })
                .collect()
        })
        .collect();
    let list: Vec<StitchNode> = nodes
        .iter()
        .enumerate()
        .map(|(i, n)| StitchNode {
            function: names[i].as_ptr(),
            args: args[i].as_ptr(),
            nargs: args[i].len(),
            after: n.2.as_ptr(),
            nafter: n.2.len(),
        })
        .collect();
    let graph = StitchGraph { name: name.as_ptr(), nodes: list.as_ptr(), count: list.len(), output };
    let mut err = [0; 1024];
    let lib = tvk_m2v_stitch(functions.as_ptr(), functions.len(), &graph, 1, err.as_mut_ptr());
    if lib.is_null() {
        Err(CStr::from_ptr(err.as_ptr()).to_string_lossy().into_owned())
    } else {
        Ok(lib)
    }
}

unsafe fn made_of(lib: *mut Lib, names: &[&str]) -> Vec<Linked> {
    names.iter().map(|n| linked(lib, n, &[])).collect()
}

/// The diamond of linked_test.m: out = 2 * (((x+x)+x) + ((x+x)+(x+x))), with the doubling
/// listed before the store it waits for.
const DIAMOND: [N; 6] = [
    ("st_double", &[Input(0)], &[5]),
    ("st_add", &[Input(1), Input(1)], &[]),
    ("st_add", &[Of(1), Input(1)], &[]),
    ("st_add", &[Of(1), Of(1)], &[]),
    ("st_add", &[Of(2), Of(3)], &[]),
    ("st_store", &[Input(0), Of(4)], &[]),
];

#[test]
fn a_stitched_diamond_with_no_output_node_links_into_a_kernel() {
    unsafe {
        let lib = many("stitch_library");
        let graph = stitched(&[lib], "tvk_stitched", &DIAMOND, -1).unwrap();
        assert_eq!(tvk_m2v_count(graph), 1);
        assert_eq!((*tvk_m2v_function(graph, 0)).stage, 5);
        let mut links = vec![linked(graph, "tvk_stitched", &[])];
        let why = kernel("stitch_kernel", &links).unwrap_err();
        assert!(why.contains("st_"), "{why}");
        links.extend(made_of(lib, &["st_add", "st_store", "st_double"]));
        kernel("stitch_kernel", &links).unwrap();
        tvk_m2v_close(graph);
        tvk_m2v_close(lib);
    }
}

#[test]
fn a_stitched_chain_returns_its_output_node_and_can_be_stitched_again() {
    unsafe {
        let lib = many("linked_library");
        let twice: [N; 2] = [("tvk_offset", &[Input(0)], &[]), ("tvk_offset", &[Of(0)], &[])];
        let inner = stitched(&[lib], "twice", &twice, 1).unwrap();
        let again: [N; 1] = [("twice", &[Input(0)], &[])];
        let outer = stitched(&[inner], "tvk_scale", &again, 0).unwrap();
        let mut links = vec![linked(outer, "tvk_scale", &[])];
        links.extend(made_of(inner, &["twice"]));
        links.extend(made_of(lib, &["tvk_offset"]));
        kernel("linked_kernel", &links).unwrap();
        tvk_m2v_close(outer);
        tvk_m2v_close(inner);
        tvk_m2v_close(lib);
    }
}

#[test]
fn a_stitched_function_reaches_a_callee_with_function_constants() {
    unsafe {
        let lib = many("linked_library");
        let nodes: [N; 1] = [("tvk_times", &[Input(0)], &[])];
        let graph = stitched(&[lib], "tvk_scale", &nodes, 0).unwrap();
        let bytes = 12345u32.to_le_bytes();
        let c = [Constant { name: ptr::null(), bytes: bytes.as_ptr(), index: 0, ty: 33, size: 4 }];
        let links = [linked(graph, "tvk_scale", &[]), linked(lib, "tvk_times", &c)];
        assert!(kernel("linked_kernel", &links).unwrap().contains(&12345));
        tvk_m2v_close(graph);
        tvk_m2v_close(lib);
    }
}

#[test]
fn a_graph_that_cannot_be_built_is_an_error_that_says_why() {
    unsafe {
        let lib = many("stitch_library");
        let cases: [(&[N], i64, &str); 11] = [
            (&[("st_missing", &[Input(0)], &[])], 0, "`st_missing` is missing"),
            (&[("st_add", &[Input(0)], &[])], 0, "takes 2 arguments"),
            (&[("st_add", &[Input(0), Input(2)], &[])], 0, "argument index 2"),
            (&[("st_add", &[Input(0), Of(7)], &[])], 0, "a node it does not have"),
            (&[("st_add", &[Input(0), Input(0)], &[3])], 0, "a node it does not have"),
            (&[("st_add", &[Input(0), Input(0)], &[])], 4, "a node it does not have"),
            (&[("st_add", &[Input(0), Of(0)], &[])], 0, "has a cycle"),
            (&[("st_load", &[Input(0)], &[]), ("st_store", &[Input(0), Input(0)], &[])], 0, "two types"),
            (&[("st_double", &[Input(0)], &[])], 0, "returns a void node"),
            (&[("st_store", &[Input(0), Input(1)], &[]), ("st_add", &[Of(0), Input(1)], &[])], 1, "void value"),
            (&[], -1, "no function node"),
        ];
        for (nodes, output, expected) in cases {
            let why = stitched(&[lib], "bad", nodes, output).unwrap_err();
            assert!(why.contains(expected), "{expected}: {why}");
        }
        tvk_m2v_close(lib);
    }
}


#[test]
fn framebuffer_fetch_translates_with_a_snapshot_field() {
    unsafe {
        let file = |name: &str| std::fs::read(format!("../../../metal/tests/{name}.air")).unwrap();
        let vertex = open(&file("flat"), "flat_v", 1);
        let fragment = open(&file("fetchcolor"), "fetchcolor_f", 2);
        let mut desc = Render {
            color: 70,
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
        // One push field names the snapshot of color 0: kind 16 (TVK_FETCHED_COLOR),
        // fragment stage, one word the layer fills with the snapshot's heap element.
        let push = std::slice::from_raw_parts(o.push, o.npush);
        let fetched: Vec<_> = push.iter().filter(|f| f[3] == 16).collect();
        assert_eq!(fetched.len(), 1, "push table {push:?}");
        assert_eq!(fetched[0][0], 16, "fragment stage mask");
        assert_eq!(fetched[0][2], 4, "one word");
        assert_eq!(fetched[0][4], 0, "color attachment index");
        tvk_m2v_free(p);
    }
}

#[test]
fn a_shader_without_a_fetch_has_no_snapshot_field() {
    unsafe {
        let file = |name: &str| std::fs::read(format!("../../../metal/tests/{name}.air")).unwrap();
        let vertex = open(&file("flat"), "flat_v", 1);
        let fragment = open(&file("color"), "color_f", 2);
        let mut desc = Render {
            color: 70,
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
        let push = std::slice::from_raw_parts(o.push, o.npush);
        assert!(push.iter().all(|f| f[3] != 16), "push table {push:?}");
        tvk_m2v_free(p);
    }
}

/// Opens every shader in $TVK_AIR_DIR, to see what the translator still refuses.
#[test]
fn shaders_in_a_folder_open() {
    let Ok(dir) = std::env::var("TVK_AIR_DIR") else { return };
    let mut refused = 0;
    for entry in std::fs::read_dir(dir).unwrap() {
        let path = entry.unwrap().path();
        let data = std::fs::read(&path).unwrap();
        match super::Library::parse(&data).map_err(|e| e.to_string()).and_then(|l| super::opened(l).map_err(|e| e.to_string())) {
            Ok(_) => {}
            Err(e) => {
                refused += 1;
                println!("{}: {e}", path.display());
            }
        }
    }
    assert_eq!(refused, 0);
}
