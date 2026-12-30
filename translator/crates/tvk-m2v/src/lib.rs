//! Own translator allocations behind opaque handles so Objective-C never frees Rust storage.
//! All views point into immutable heap allocations. The caller owns the handle lifetime.
mod profile;
use metal2vulkan::{
    library::{FunctionConstantValue, FunctionConstantValues, FunctionStage, Library},
    metal,
    pipeline::*,
    stitch, vk, Budget,
};
use std::{
    ffi::{c_char, c_void, CStr, CString},
    panic::{catch_unwind, AssertUnwindSafe},
    ptr,
    time::{Duration, Instant},
};
type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;
/// `TVK_IN_TABLE` in tvk_m2v.h.
const IN_TABLE: u32 = 1 << 31;

fn budget() -> Budget {
    Budget::with_deadline(Instant::now().checked_add(Duration::from_secs(20)))
}

#[repr(C)]
pub struct FnInfo {
    name: *const c_char,
    reflection: *const c_char,
    stage: u32,
}
pub struct Lib {
    library: Library,
    functions: Vec<(FnInfo, CString, CString)>,
}
#[repr(C)]
#[derive(Default)]
pub struct Render {
    color: u32,
    depth: u32,
    attrs: [[u32; 3]; 31],
    layouts: [[u32; 3]; 31],
}
#[repr(C)]
#[derive(Default)]
struct Module {
    words: *const u32,
    bytes: usize,
    entry: *const c_char,
}
#[repr(C)]
#[derive(Default)]
pub struct Output {
    vertex: Module,
    fragment: Module,
    compute: Module,
    nvb: usize,
    nva: usize,
    nbinding: usize,
    nrange: usize,
    npush: usize,
    nspec: usize,
    vb: *const [u32; 4],
    va: *const [u32; 4],
    bindings: *const [u32; 6],
    ranges: *const [u32; 3],
    push: *const [u32; 7],
    spec: *const [u32; 2],
    json: *const c_char,
}
#[derive(Default)]
pub struct Pipe {
    view: Output,
    stages: Vec<StageModule>,
    json: CString,
    vb: Vec<[u32; 4]>,
    va: Vec<[u32; 4]>,
    bindings: Vec<[u32; 6]>,
    ranges: Vec<[u32; 3]>,
    push: Vec<[u32; 7]>,
    spec: Vec<[u32; 2]>,
    samplers: Vec<SamplerOut>,
}
/// `TVKSamplerDesc` in tvk_m2v.h.
#[repr(C)]
pub struct SamplerOut {
    words: [u32; 8],
    lod: [f32; 2],
}

fn guarded<T>(error: *mut c_char, body: impl FnOnce() -> Result<T>) -> *mut T {
    let why = match catch_unwind(AssertUnwindSafe(|| {
        body().map(Box::new).map_err(|e| e.to_string())
    })) {
        Ok(Ok(value)) => return Box::into_raw(value),
        Ok(Err(reason)) => reason,
        Err(payload) => {
            std::mem::forget(payload);
            String::from("translator panic caught")
        }
    };
    if !error.is_null() {
        let n = why.floor_char_boundary(1023);
        unsafe {
            ptr::copy_nonoverlapping(why.as_ptr(), error.cast(), n);
            *error.add(n) = 0;
        }
    }
    ptr::null_mut()
}

#[no_mangle]
pub extern "C" fn tvk_m2v_abi() -> u32 {
    1
}

#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_open(data: *const u8, len: usize, error: *mut c_char) -> *mut Lib {
    guarded(error, || {
        if data.is_null() || !(1..=16 * 1024 * 1024).contains(&len) {
            return Err("invalid AIR/metallib input (limit 16 MiB)".into());
        }
        opened(Library::parse(std::slice::from_raw_parts(data, len))?)
    })
}

/// The handle for `library`, with each function's name, reflection and type.
fn opened(library: Library) -> Result<Lib> {
    let mut functions = vec![];
    let budget = budget();
    for (i, f) in library.functions().enumerate() {
        if i >= 16384 {
            return Err("library exceeds 16384 functions".into());
        }
        let name = CString::new(f.name)?;
        let reflection = CString::new(serde_json::to_vec(
            &library.function_at(i as u32)?.reflection(&budget)?,
        )?)?;
        let stage = match f.stage {
            FunctionStage::Vertex => 1,
            FunctionStage::Fragment => 2,
            FunctionStage::Kernel => 3,
            FunctionStage::Visible => 5, // MTLFunctionTypeVisible: linked, never a stage
            _ => 0,
        };
        functions.push((
            FnInfo {
                name: name.as_ptr(),
                reflection: reflection.as_ptr(),
                stage,
            },
            name,
            reflection,
        ))
    }
    if functions.is_empty() {
        return Err("library has no functions".into());
    }
    Ok(Lib { library, functions })
}
/// `TVKStitchFn` in tvk_m2v.h: one function a graph may call.
#[repr(C)]
pub struct StitchFn {
    lib: *const Lib,
    index: usize,
}

/// `TVKStitchArg`: kind 0 is an argument of the stitched function, 1 another node.
#[repr(C)]
pub struct StitchArg {
    kind: u32,
    index: u32,
}

/// `TVKStitchNode`.
#[repr(C)]
pub struct StitchNode {
    function: *const c_char,
    args: *const StitchArg,
    nargs: usize,
    after: *const u32,
    nafter: usize,
}

/// `TVKStitchGraph`; `output` is -1 where the graph has no output node.
#[repr(C)]
pub struct StitchGraph {
    name: *const c_char,
    nodes: *const StitchNode,
    count: usize,
    output: i64,
}

unsafe fn list<'a, T>(items: *const T, count: usize) -> Result<&'a [T]> {
    if count > 1024 || (count != 0 && items.is_null()) {
        return Err("function stitching: invalid list (limit 1024)".into());
    }
    Ok(if count == 0 { &[] } else { std::slice::from_raw_parts(items, count) })
}

unsafe fn text(s: *const c_char) -> Result<String> {
    if s.is_null() {
        return Err("function stitching: missing name".into());
    }
    Ok(CStr::from_ptr(s).to_str()?.to_owned())
}

/// A library of one visible function per graph.
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_stitch(
    functions: *const StitchFn,
    nfunctions: usize,
    graphs: *const StitchGraph,
    ngraphs: usize,
    error: *mut c_char,
) -> *mut Lib {
    guarded(error, || {
        let mut held = vec![];
        for f in list(functions, nfunctions)? {
            let library = &f.lib.as_ref().ok_or("function stitching: missing library")?.library;
            let function = library.function_at(f.index.try_into()?)?;
            if function.info().stage != FunctionStage::Visible {
                return Err("function stitching: a function is not a visible function".into());
            }
            held.push(function);
        }
        let mut modules: Vec<&[u8]> = vec![];
        let mut names: Vec<(&str, u32)> = vec![];
        for function in &held {
            let code = function.bitcode();
            let at = match modules.iter().position(|m| *m == code) {
                Some(at) => at,
                None => {
                    modules.push(code);
                    modules.len() - 1
                }
            } as u32;
            let name = function.info().name;
            match names.iter().find(|(n, _)| *n == name) {
                Some(&(_, other)) if other != at => {
                    return Err(format!("function stitching: two functions named `{name}`").into());
                }
                Some(_) => {}
                None => names.push((name, at)),
            }
        }
        let mut made = vec![];
        for g in list(graphs, ngraphs)? {
            let mut nodes = vec![];
            for n in list(g.nodes, g.count)? {
                let mut args = vec![];
                for a in list(n.args, n.nargs)? {
                    args.push(match a.kind {
                        0 => stitch::Arg::Input(a.index),
                        1 => stitch::Arg::Node(a.index),
                        _ => return Err("function stitching: unknown argument kind".into()),
                    });
                }
                nodes.push(stitch::Node {
                    function: text(n.function)?,
                    args,
                    after: list(n.after, n.nafter)?.to_vec(),
                });
            }
            made.push(stitch::Graph {
                name: text(g.name)?,
                nodes,
                output: match g.output {
                    -1 => None,
                    n => Some(u32::try_from(n)?),
                },
            });
        }
        let code = stitch::encode(&modules, &names, &made);
        if code.len() > 64 * 1024 * 1024 {
            return Err("function stitching: the functions are too large".into());
        }
        // Built once here for its reason; the library builds it again from the same bytes.
        stitch::check(&code, &budget()).map_err(|e| e.to_string())?;
        opened(Library::stitched(&code)?)
    })
}

#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_count(lib: *const Lib) -> usize {
    lib.as_ref().map_or(0, |l| l.functions.len())
}
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_function(lib: *const Lib, index: usize) -> *const FnInfo {
    lib.as_ref()
        .and_then(|l| l.functions.get(index))
        .map_or(ptr::null(), |f| &f.0)
}
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_output(pipe: *const Pipe) -> *const Output {
    pipe.as_ref().map_or(ptr::null(), |p| &p.view)
}
unsafe fn release<T>(p: *mut T) {
    if !p.is_null() {
        if let Err(payload) = catch_unwind(AssertUnwindSafe(|| drop(Box::from_raw(p)))) {
            std::mem::forget(payload)
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_close(lib: *mut Lib) {
    release(lib)
}
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_free(pipe: *mut Pipe) {
    release(pipe)
}

#[repr(C)]
pub struct Constant {
    name: *const c_char,
    bytes: *const u8,
    index: u32,
    ty: u32,
    size: u32,
}
unsafe fn constants(list: *const Constant, n: usize) -> Result<FunctionConstantValues> {
    let mut values = FunctionConstantValues::defaults();
    if n > 4096 || (n != 0 && list.is_null()) {
        return Err("invalid function constant list".into());
    }
    for i in 0..n {
        let c = &*list.add(i);
        if c.bytes.is_null() || c.size == 0 || c.size > 64 {
            return Err("invalid function constant value".into());
        }
        let bytes = std::slice::from_raw_parts(c.bytes, c.size as usize);
        let value = FunctionConstantValue::new(metal::DataType::try_from(c.ty)?, bytes);
        values = if c.name.is_null() {
            values.with_index(c.index, value)
        } else {
            values.with_name(CStr::from_ptr(c.name).to_str()?, value)
        };
    }
    Ok(values)
}
unsafe fn specialized(
    lib: *const Lib,
    index: usize,
    list: *const Constant,
    n: usize,
) -> Result<StageSource> {
    let library = &lib.as_ref().ok_or("missing shader library")?.library;
    let mut d = FunctionDescriptor::new(library.function_at(index.try_into()?)?);
    d.constants = constants(list, n)?;
    Ok(StageSource::Function(d))
}
/// `TVKLinked` in tvk_m2v.h: one function of `MTLLinkedFunctions`.
#[repr(C)]
pub struct Linked {
    lib: *const Lib,
    index: usize,
    constants: *const Constant,
    count: usize,
    name: *const c_char,
    specialized: u32,
    private_function: u32,
}

/// `TVKLinks` in tvk_m2v.h.
#[repr(C)]
pub struct Links {
    list: *const Linked,
    count: usize,
}

/// Add the functions of `links` to the stage. The translator merges and inlines them.
unsafe fn link(stage: &mut StageSource, links: *const Links) -> Result<()> {
    let Some(links) = links.as_ref() else { return Ok(()) };
    if links.count == 0 {
        return Ok(());
    }
    if links.count > 256 || links.list.is_null() {
        return Err("invalid linked function list".into());
    }
    let StageSource::Function(d) = stage else {
        return Err("linked functions need a function stage".into());
    };
    for i in 0..links.count {
        let l = &*links.list.add(i);
        let library = &l.lib.as_ref().ok_or("missing linked library")?.library;
        let mut f = LinkedFunction::new(library.function_at(l.index.try_into()?)?);
        if f.function.info().stage != FunctionStage::Visible {
            return Err("linked function is not a visible function".into());
        }
        f.constants = constants(l.constants, l.count)?;
        f.specialized = l.specialized != 0 || l.count != 0;
        if !l.name.is_null() {
            f.specialized_name = Some(CStr::from_ptr(l.name).to_str()?.into());
        }
        if l.private_function != 0 {
            d.linked.private_functions.push(f);
        } else {
            d.linked.functions.push(f);
        }
    }
    Ok(())
}

#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_render(
    v: *const Lib,
    vi: usize,
    f: *const Lib,
    fi: usize,
    r: *const Render,
    error: *mut c_char,
) -> *mut Pipe {
    tvk_m2v_render_constants(v, vi, ptr::null(), 0, f, fi, ptr::null(), 0, r, error)
}
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_render_constants(
    v: *const Lib,
    vi: usize,
    vc: *const Constant,
    nvc: usize,
    f: *const Lib,
    fi: usize,
    fc: *const Constant,
    nfc: usize,
    r: *const Render,
    error: *mut c_char,
) -> *mut Pipe {
    tvk_m2v_render_targets(v, vi, vc, nvc, f, fi, fc, nfc, r, ptr::null(), error)
}

// Keep the original descriptor size for callers built against ABI 1.
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_normalized(
    original: *const Pipe,
    v: *const Lib,
    vi: usize,
    vc: *const Constant,
    nvc: usize,
    f: *const Lib,
    fi: usize,
    fc: *const Constant,
    nfc: usize,
    r: *const Render,
    formats: *const [u32; 8],
    error: *mut c_char,
) -> *mut Pipe {
    let Some(base) = original.as_ref() else { return ptr::null_mut() };
    let (candidate, mask) = metal2vulkan::normalized_fragment(|| {
        tvk_m2v_render_targets(v, vi, vc, nvc, f, fi, fc, nfc, r, formats, error)
    });
    let Some(alt) = candidate.as_ref() else { return ptr::null_mut() };
    let mut checked = 0u32;
    for &[stage, _, size, kind, slot, _, _] in &base.push {
        if stage == 16 && kind == 3 && size == 8 && slot < 31 {
            checked |= 1 << slot;
        }
    }
    // Reuse the original layout, immutable resources and draw bindings.
    if mask == 0 || mask & !checked != 0 || base.push != alt.push
        || base.bindings != alt.bindings || base.ranges != alt.ranges
        || base.spec != alt.spec || base.json != alt.json
        || alt.view.fragment.bytes >= base.view.fragment.bytes
    {
        tvk_m2v_free(candidate);
        return ptr::null_mut();
    }
    candidate
}

#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_render_targets(
    v: *const Lib,
    vi: usize,
    vc: *const Constant,
    nvc: usize,
    f: *const Lib,
    fi: usize,
    fc: *const Constant,
    nfc: usize,
    r: *const Render,
    formats: *const [u32; 8],
    error: *mut c_char,
) -> *mut Pipe {
    tvk_m2v_render_linked(v, vi, vc, nvc, ptr::null(), f, fi, fc, nfc, ptr::null(), r, formats, error)
}

/// `tvk_m2v_render_targets` with each stage's linked functions.
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_render_linked(
    v: *const Lib,
    vi: usize,
    vc: *const Constant,
    nvc: usize,
    vl: *const Links,
    f: *const Lib,
    fi: usize,
    fc: *const Constant,
    nfc: usize,
    fl: *const Links,
    r: *const Render,
    formats: *const [u32; 8],
    error: *mut c_char,
) -> *mut Pipe {
    guarded(error, || {
        let r = r.as_ref().ok_or("missing render descriptor")?;
        let mut vertex = specialized(v, vi, vc, nvc)?;
        link(&mut vertex, vl)?;
        let mut fragment = specialized(f, fi, fc, nfc)?;
        link(&mut fragment, fl)?;
        let mut d = RenderPipelineDescriptor::new(vertex);
        d.fragment = Some(fragment);
        let single = [r.color, 0, 0, 0, 0, 0, 0, 0];
        for (index, &format) in formats.as_ref().unwrap_or(&single).iter().enumerate() {
            if format != 0 {
                d.color_attachments[index] = Some(ColorAttachmentDescriptor::new(
                    metal::PixelFormat::try_from(format)?,
                ));
            }
        }
        if r.depth != 0 {
            d.depth_format = Some(metal::PixelFormat::try_from(r.depth)?)
        }
        let mut vd = VertexDescriptor::new();
        for (i, &[format, offset, b]) in r.attrs.iter().enumerate() {
            if format == 0 {
                continue;
            }
            let &[stride, step, rate] = r
                .layouts
                .get(b as usize)
                .ok_or("invalid vertex buffer index")?;
            let mut l = VertexBufferLayoutDescriptor::new(Some(stride));
            l.step_function = metal::VertexStepFunction::try_from(step)?;
            l.step_rate = rate;
            vd.layouts.insert(b, l);
            vd.attributes.insert(
                i as u32,
                VertexAttributeDescriptor::new(metal::VertexFormat::try_from(format)?, offset, b),
            );
        }
        if !vd.attributes.is_empty() {
            d.vertex_descriptor = Some(vd)
        }
        let p = profile::device()?.compile_render_pipeline(&d, &budget())?;
        make_pipe(
            p.stages,
            p.layout,
            p.interface,
            p.dependencies,
            p.vertex_input,
        )
    })
}
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_compute(
    lib: *const Lib,
    index: usize,
    error: *mut c_char,
) -> *mut Pipe {
    tvk_m2v_compute_constants(lib, index, ptr::null(), 0, ptr::null_mut(), error)
}

#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_compute_constants(
    lib: *const Lib,
    index: usize,
    values: *const Constant,
    count: usize,
    limits: *mut [u32; 3],
    error: *mut c_char,
) -> *mut Pipe {
    tvk_m2v_compute_linked(lib, index, values, count, ptr::null(), limits, error)
}

/// `tvk_m2v_compute_constants` with linked functions.
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_compute_linked(
    lib: *const Lib,
    index: usize,
    values: *const Constant,
    count: usize,
    links: *const Links,
    limits: *mut [u32; 3],
    error: *mut c_char,
) -> *mut Pipe {
    guarded(error, || {
        let mut stage = specialized(lib, index, values, count)?;
        link(&mut stage, links)?;
        let d = ComputePipelineDescriptor::new(stage);
        let p = profile::device()?.compile_compute_pipeline(&d, &budget())?;
        if let Some(out) = limits.as_mut() {
            let info = &p.metal_info;
            *out = [
                info.max_total_threads_per_threadgroup.min(512),
                info.thread_execution_width,
                info.static_threadgroup_memory_length,
            ];
        }
        make_pipe(
            vec![p.stage],
            p.layout,
            p.interface,
            p.dependencies,
            VertexInputState::default(),
        )
    })
}
// The generic heap layout reserves all seven arrays. Even unused bindings would
// consume units on the 320M. Restrict set 1 to declared Binding/DescriptorSet
// pairs from the emitted modules, without changing any SPIR-V or binding number.
fn heap_masks(stages: &[StageModule]) -> Result<[u32; 7]> {
    let mut masks = [0; 7];
    for stage in stages {
        let mut decorations = std::collections::BTreeMap::new();
        let mut words = &stage.spirv[5..];
        while !words.is_empty() {
            let n = (words[0] >> 16) as usize;
            if n == 0 || n > words.len() {
                return Err("malformed SPIR-V instruction".into());
            }
            if words[0] & 65535 == 71 && n == 4 {
                let d = decorations.entry(words[1]).or_insert((None, None));
                match words[2] {
                    33 => d.0 = Some(words[3]),
                    34 => d.1 = Some(words[3]),
                    _ => {}
                }
            }
            words = &words[n..];
        }
        for (binding, set) in decorations.values() {
            if *set == Some(1) {
                let b = binding.ok_or("missing heap binding")?;
                if !matches!(b, 0 | 2) && !(b == 1 && stage.stage == vk::ShaderStage::COMPUTE) {
                    return Err(format!("unsupported heap binding {b}").into());
                }
                masks[b as usize] |= stage.stage.as_raw();
            }
        }
    }
    Ok(masks)
}

fn make_pipe(
    stages: Vec<StageModule>,
    mut layout: PipelineLayout,
    interface: PipelineInterface,
    dependencies: Vec<RuntimeDependency>,
    vertex: VertexInputState,
) -> Result<Pipe> {
    for d in &dependencies {
        if !matches!(d.fact, RuntimeFact::AddressAlignment { .. }) {
            return Err(format!("unsupported runtime dependency {:?}", d.fact).into());
        }
    }
    let masks = heap_masks(&stages)?;
    for set in &mut layout.sets {
        if set.set == 1 {
            set.bindings.retain_mut(|b| {
                let mask = masks[b.binding as usize];
                b.stages = vk::ShaderStageFlags::from_raw(mask);
                mask != 0
            });
        }
    }
    let meta: Vec<_> = stages
        .iter()
        .map(|s| (&s.precision_notes, &s.specialization))
        .collect();
    let json = CString::new(serde_json::to_vec(
        &serde_json::json!({"layout":layout,"interface":interface,"dependencies":dependencies,"vertex_input":vertex,"stages":meta}),
    )?)?;
    #[cfg(test)]
    println!("{}", json.to_string_lossy());
    let mut p = Pipe {
        json,
        stages,
        ..Default::default()
    };
    if !vertex.pulled.is_empty() {
        return Err("vertex pulling unsupported".into());
    }
    for b in vertex.bindings {
        let VertexStride::Static(stride) = b.stride else {
            return Err("dynamic vertex stride unsupported".into());
        };
        if b.divisor != 1 {
            return Err("instance divisor unsupported".into());
        }
        p.vb.push([
            b.binding,
            b.buffer_index,
            stride,
            b.input_rate.as_raw() as u32,
        ]);
    }
    for a in vertex.attributes {
        p.va.push([a.location, a.binding, a.format.as_raw() as u32, a.offset])
    }
    for set in layout.sets {
        if set.flags.as_raw() != 0 || set.set > 1 {
            return Err("unsupported descriptor set".into());
        }
        for b in set.bindings {
            if b.flags.as_raw() != 0 {
                return Err("unsupported descriptor flags".into());
            }
            let index = match b.source {
                BindingSource::Buffer(slot) => slot.index,
                BindingSource::IdentityArray => u32::MAX,
                _ => return Err("unsupported binding source".into()),
            };
            p.bindings.push([
                set.set,
                b.binding,
                b.ty.as_raw() as u32,
                b.count,
                b.stages.as_raw(),
                index,
            ]);
        }
    }
    for r in layout.push_constants {
        p.ranges.push([r.stages.as_raw(), r.offset, r.size])
    }
    let mut gaps = Vec::new();
    for stage in interface.push {
        let mask = match stage.stage {
            Stage::Vertex => 1,
            Stage::Fragment => 16,
            Stage::Kernel => 32,
            _ => return Err("unsupported stage".into()),
        };
        for field in stage.fields {
            // Fields past the 128 byte push block live in a table the caller fills per draw.
            let offset = match field.loc {
                PushLoc::Push { offset } => offset,
                PushLoc::ArgumentTable { offset } => offset | IN_TABLE,
                _ => return Err("unsupported push location".into()),
            };
            use PushField::*;
            let (kind, i) = match field.field {
                SlotGuestBase(s) => (
                    match s.class {
                        SlotClass::Buffer => 1,
                        SlotClass::Texture => match interface.slots.get(&s) {
                            Some(SlotInterface::Texture(t)) if t.storage => {
                                if mask != 32 || t.access.read || !t.access.write ||
                                    t.texture_type != metal::TextureType::Type2D ||
                                    t.sampled_type != SampledType::Float {
                                    return Err("need write-only float 2D compute storage image".into());
                                }
                                15
                            }
                            _ => 2,
                        },
                        SlotClass::Sampler => 3,
                    },
                    s.index,
                ),
                SlotBindOffset(s) => (4, s.index),
                TextureLevels(s) => (5, s.index),
                TextureLevelBase(s) => (6, s.index),
                DispatchRegion => (7, 0),
                TailWord => (8, 0),
                TextureSize(s) => (9, s.index),
                SlotBounds(s) => (10, s.index),
                ZeroAddress => (11, 0),
                ArgumentTableAddress => (12, 0),
                ConstantDataAddress => (13, 0),
                ConstexprSampler(c) => {
                    let device = profile::device()?;
                    let d = c
                        .constexpr_sampler(device.profile())?
                        .ok_or("built-in sampler without a state")?;
                    p.samplers.push(SamplerOut {
                        words: [
                            d.mag_filter.as_raw() as u32,
                            d.min_filter.as_raw() as u32,
                            d.mipmap_mode.as_raw() as u32,
                            d.address_mode_u.as_raw() as u32,
                            d.address_mode_v.as_raw() as u32,
                            d.address_mode_w.as_raw() as u32,
                            d.border_color.as_raw() as u32,
                            d.compare.map_or(u32::MAX, |c| c.as_raw() as u32),
                        ],
                        lod: [d.min_lod, d.max_lod],
                    });
                    (14, p.samplers.len() as u32 - 1)
                }
                // The layer fills this word with the heap element of the snapshot it
                // copies out of color attachment `color` before the draw
                // (TVK_FETCHED_COLOR in tvk_m2v.h).
                FetchedColor { color, .. } => (16, color),
                // Name every gap at once: each try on the real machine is slow.
                other => {
                    gaps.push(format!("{other:?}"));
                    continue;
                }
            };
            let mut alignment = 1;
            let mut minimum = 0;
            if kind == 12 {
                minimum = stage.argument_table_size;
            }
            if let SlotGuestBase(s) = field.field {
                if s.class == SlotClass::Buffer {
                    for d in &dependencies {
                        if let RuntimeFact::AddressAlignment { slot, align } = d.fact {
                            if slot == s {
                                alignment = align
                            }
                        }
                    }
                    if let Some(SlotInterface::Buffer(b)) = interface.slots.get(&s) {
                        match b.window {
                            Window::Bounded { start, len } if start >= 0 => {
                                minimum = u32::try_from(
                                    (start as u64)
                                        .checked_add(len)
                                        .ok_or("buffer range overflow")?,
                                )?
                            }
                            Window::Whole => {}
                            _ => return Err("unsupported buffer range".into()),
                        }
                    } else {
                        return Err("missing buffer interface".into());
                    }
                }
            }
            p.push
                .push([mask, offset, field.size, kind, i, alignment, minimum])
        }
    }
    if !gaps.is_empty() {
        return Err(format!("unsupported push fields {}", gaps.join(", ")).into());
    }
    let v = &mut p.view;
    for s in &p.stages {
        if s.required_subgroup_size.is_some()
            || s.stage_flags.as_raw() != 0
        {
            return Err("unsupported subgroup mode".into());
        }
        let m = Module {
            words: s.spirv.as_ptr(),
            bytes: s.spirv.len() * 4,
            entry: s.entry_point.as_ptr(),
        };
        match s.stage {
            vk::ShaderStage::VERTEX => v.vertex = m,
            vk::ShaderStage::FRAGMENT => v.fragment = m,
            vk::ShaderStage::COMPUTE => v.compute = m,
            _ => return Err("unsupported shader stage".into()),
        }
        for c in &s.specialization.constants {
            let kind = match c.key {
                SpecKey::LocalSize(axis) | SpecKey::WorkgroupSize(axis) => match axis {
                    Axis::X => 1,
                    Axis::Y => 2,
                    Axis::Z => 3,
                    _ => return Err("unknown axis".into()),
                },
                SpecKey::FlatLocalSize => 4,
                SpecKey::TgLength(slot) if slot < 31 => 5 + slot,
                SpecKey::MultiRegion if s.stage == vk::ShaderStage::COMPUTE => 36,
                SpecKey::DeepThreadgroup | SpecKey::MultiRegion if c.default == 0 => continue,
                // Off by default, and off is right for lines and triangles. A point of size 0
                // is then drawn instead of skipped.
                SpecKey::PointClass
                | SpecKey::TexelBufferWords { .. }
                | SpecKey::TextureRows { .. }
                    if c.default == 0 =>
                {
                    continue
                }
                other => return Err(format!("unsupported specialization {other:?}").into()),
            };
            p.spec.push([c.id, kind])
        }
    }
    v.json = p.json.as_ptr();
    v.vb = p.vb.as_ptr();
    v.nvb = p.vb.len();
    v.va = p.va.as_ptr();
    v.nva = p.va.len();
    v.bindings = p.bindings.as_ptr();
    v.nbinding = p.bindings.len();
    v.ranges = p.ranges.as_ptr();
    v.nrange = p.ranges.len();
    v.push = p.push.as_ptr();
    v.npush = p.push.len();
    v.spec = p.spec.as_ptr();
    v.nspec = p.spec.len();
    Ok(p)
}
/// # Safety
/// `pipe` is live and `bytes` is writable.
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_constant_data(
    pipe: *const Pipe,
    stage: u32,
    bytes: *mut usize,
) -> *const c_void {
    let found = (*pipe).stages.iter().find(|s| {
        let mask = match s.stage {
            vk::ShaderStage::VERTEX => 1,
            vk::ShaderStage::FRAGMENT => 16,
            _ => 32,
        };
        mask == stage
    });
    match found.and_then(|s| s.constant_data.as_ref()) {
        Some(d) => {
            *bytes = d.len();
            d.as_ptr().cast()
        }
        None => {
            *bytes = 0;
            std::ptr::null()
        }
    }
}
/// # Safety
/// `pipe` is live and `count` is writable.
#[no_mangle]
pub unsafe extern "C" fn tvk_m2v_samplers(pipe: *const Pipe, count: *mut usize) -> *const SamplerOut {
    let list = &(*pipe).samplers;
    *count = list.len();
    list.as_ptr()
}
#[cfg(test)]
mod tests;
