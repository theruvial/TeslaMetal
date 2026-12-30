//! Function stitching (`MTLFunctionStitchingGraph`), built from Apple's public documentation.
//!
//! A graph becomes a visible function that calls its nodes, so linking treats it like any other.
//! There is no bitcode writer here, so a stitched "module" is a small byte string (magic, the
//! callees' own modules, the graphs) that [`crate::decode`] turns into a [`Decoded`] each time.
//! It travels, hashes and caches like bitcode. Added 2026-12-30 for Core Image.
//!
//! The callees are not copied in: whoever links a stitched function links them too.

use std::collections::BTreeMap;

use crate::abi::{
    AirAbi, VisibleFunction, VisibleFunctionRef, VisibleOutput, VisibleParam, VisibleParamKind,
    VisibleSymbol, VisibleTarget,
};
use crate::bitcode::Decoded;
use crate::budget::{Budget, Meter};
use crate::error::{invariant, DiagName, Error};
use crate::ir::{
    ArgIdx, Body, Callee, Const, Constant, FuncId, Function, Inst, InstKind, Module, ModuleParts,
    Type, TypeId, Value,
};

/// The first bytes of a stitched module; no bitcode or metallib starts with them.
pub const MAGIC: &[u8] = b"TVKSTCH1";

/// Stitched modules whose callees are stitched modules, at most this deep.
const DEPTH: u32 = 16;
/// Modules, functions, graphs, nodes per graph, and arguments or dependencies per node.
const MOST: usize = 1024;

/// Where a node's argument comes from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Arg {
    /// `MTLFunctionStitchingInputNode`: this argument of the stitched function.
    Input(u32),
    /// The value of another function node, by its index in [`Graph::nodes`].
    Node(u32),
}

/// `MTLFunctionStitchingFunctionNode`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Node {
    /// The function to call.
    pub function: String,
    /// Its arguments, in order.
    pub args: Vec<Arg>,
    /// Nodes to call before this one.
    pub after: Vec<u32>,
}

/// `MTLFunctionStitchingGraph`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Graph {
    /// The stitched function's name.
    pub name: String,
    /// Every node; each is called once.
    pub nodes: Vec<Node>,
    /// The node whose value the function returns; `None` for a `void` function.
    pub output: Option<u32>,
}

/// Why a stitched module cannot be built.
#[derive(Debug)]
pub enum Refusal {
    /// The graph asks for something that cannot be done; the text says what.
    Graph(String),
    /// A callee's module, a budget, or an invariant.
    Air(Error),
}

impl From<Error> for Refusal {
    fn from(e: Error) -> Refusal {
        Refusal::Air(e)
    }
}

impl std::fmt::Display for Refusal {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Refusal::Graph(why) => write!(f, "function stitching: {why}"),
            Refusal::Air(e) => write!(f, "function stitching: {e}"),
        }
    }
}

fn refuse<T>(why: impl Into<String>) -> Result<T, Refusal> {
    Err(Refusal::Graph(why.into()))
}

/// The bytes of a stitched module. `functions` pairs each callable name with its module's index
/// in `modules`.
pub fn encode(modules: &[&[u8]], functions: &[(&str, u32)], graphs: &[Graph]) -> Vec<u8> {
    fn word(out: &mut Vec<u8>, n: usize) {
        out.extend_from_slice(&u32::try_from(n).unwrap_or(u32::MAX).to_le_bytes());
    }
    fn text(out: &mut Vec<u8>, s: &[u8]) {
        word(out, s.len());
        out.extend_from_slice(s);
    }
    let mut out = MAGIC.to_vec();
    word(&mut out, modules.len());
    for m in modules {
        text(&mut out, m);
    }
    word(&mut out, functions.len());
    for (name, module) in functions {
        text(&mut out, name.as_bytes());
        word(&mut out, *module as usize);
    }
    word(&mut out, graphs.len());
    for g in graphs {
        text(&mut out, g.name.as_bytes());
        word(&mut out, g.output.map_or(u32::MAX as usize, |n| n as usize));
        word(&mut out, g.nodes.len());
        for n in &g.nodes {
            text(&mut out, n.function.as_bytes());
            word(&mut out, n.args.len());
            for a in &n.args {
                let (tag, i) = match *a {
                    Arg::Input(i) => (0, i),
                    Arg::Node(i) => (1, i),
                };
                word(&mut out, tag);
                word(&mut out, i as usize);
            }
            word(&mut out, n.after.len());
            for &d in &n.after {
                word(&mut out, d as usize);
            }
        }
    }
    out
}

struct Reader<'a>(&'a [u8]);

impl<'a> Reader<'a> {
    fn bytes(&mut self, n: usize) -> Result<&'a [u8], Refusal> {
        if n > self.0.len() {
            return refuse("truncated stitched module");
        }
        let (head, tail) = self.0.split_at(n);
        self.0 = tail;
        Ok(head)
    }
    fn word(&mut self) -> Result<u32, Refusal> {
        let b = self.bytes(4)?;
        Ok(u32::from_le_bytes(b.try_into().map_err(|_| invariant("a word"))?))
    }
    fn count(&mut self) -> Result<usize, Refusal> {
        let n = self.word()? as usize;
        if n > MOST {
            return refuse("too many items (limit 1024)");
        }
        Ok(n)
    }
    fn slice(&mut self) -> Result<&'a [u8], Refusal> {
        let n = self.word()? as usize;
        self.bytes(n)
    }
    fn text(&mut self) -> Result<String, Refusal> {
        match std::str::from_utf8(self.slice()?) {
            Ok(s) if !s.is_empty() => Ok(s.to_owned()),
            _ => refuse("a name is empty or not UTF-8"),
        }
    }
}

/// Build the module once under `budget`, to say why where it cannot be.
pub fn check(bytes: &[u8], budget: &Budget) -> Result<(), Refusal> {
    decode(bytes, &mut Meter::new(budget)).map(drop)
}

/// Build the module [`encode`] describes.
pub fn decode(bytes: &[u8], m: &mut Meter) -> Result<Decoded, Refusal> {
    decode_at(bytes, DEPTH, m)
}

fn decode_at(bytes: &[u8], depth: u32, m: &mut Meter) -> Result<Decoded, Refusal> {
    let Some(rest) = bytes.strip_prefix(MAGIC) else {
        return refuse("not a stitched module");
    };
    let mut r = Reader(rest);
    let mut modules = Vec::new();
    for _ in 0..r.count()? {
        let code = r.slice()?;
        m.tick(1)?;
        modules.push(if code.starts_with(MAGIC) {
            let Some(depth) = depth.checked_sub(1) else {
                return refuse("stitched functions nest too deep");
            };
            decode_at(code, depth, m)?
        } else {
            crate::decode(code, m)?
        });
    }
    let mut functions = BTreeMap::new();
    for _ in 0..r.count()? {
        let name = r.text()?;
        let module = r.word()? as usize;
        if module >= modules.len() || functions.insert(name, module).is_some() {
            return refuse("two functions have one name");
        }
    }
    let mut graphs = Vec::new();
    for _ in 0..r.count()? {
        let name = r.text()?;
        let output = Some(r.word()?).filter(|&n| n != u32::MAX);
        let mut nodes = Vec::new();
        for _ in 0..r.count()? {
            let function = r.text()?;
            let mut args = Vec::new();
            for _ in 0..r.count()? {
                args.push(match (r.word()?, r.word()?) {
                    (0, i) => Arg::Input(i),
                    (1, i) => Arg::Node(i),
                    _ => return refuse("unknown argument kind"),
                });
            }
            let mut after = Vec::new();
            for _ in 0..r.count()? {
                after.push(r.word()?);
            }
            m.tick(1)?;
            nodes.push(Node {
                function,
                args,
                after,
            });
        }
        graphs.push(Graph {
            name,
            nodes,
            output,
        });
    }
    build(&modules, &functions, &graphs, m)
}

/// The order to call a graph's nodes: list order, each after what it depends on.
fn order(g: &Graph, m: &mut Meter) -> Result<Vec<usize>, Refusal> {
    let needs = |n: &Node| -> Vec<u32> {
        let args = n.args.iter().filter_map(|a| match *a {
            Arg::Node(i) => Some(i),
            Arg::Input(_) => None,
        });
        n.after.iter().copied().chain(args).collect()
    };
    // 0: not seen, 1: waiting for what it needs, 2: placed.
    let mut state = vec![0u8; g.nodes.len()];
    let mut placed = Vec::with_capacity(g.nodes.len());
    for first in 0..g.nodes.len() {
        let mut stack = vec![first];
        while let Some(&at) = stack.last() {
            m.tick(1)?;
            let (Some(node), Some(&s)) = (g.nodes.get(at), state.get(at)) else {
                return refuse(format!("`{}` names a node it does not have", g.name));
            };
            let mut waiting = false;
            if s != 2 {
                for next in needs(node) {
                    m.tick(1)?;
                    match state.get(next as usize) {
                        Some(2) => {}
                        Some(1) if s == 1 => {
                            return refuse(format!("`{}` has a cycle", g.name));
                        }
                        Some(_) => {
                            stack.push(next as usize);
                            waiting = true;
                        }
                        None => {
                            return refuse(format!("`{}` names a node it does not have", g.name));
                        }
                    }
                }
            }
            if let Some(slot) = state.get_mut(at) {
                if s == 2 {
                    stack.pop();
                } else if waiting {
                    *slot = 1;
                } else {
                    *slot = 2;
                    placed.push(at);
                    stack.pop();
                }
            }
        }
    }
    Ok(placed)
}

/// Copy type `id` of `from` into `into`; equal types get equal ids.
fn bring(
    from: &ModuleParts,
    id: TypeId,
    into: &mut ModuleParts,
    depth: u32,
    m: &mut Meter,
) -> Result<TypeId, Refusal> {
    let Some(depth) = depth.checked_sub(1) else {
        return refuse("a parameter type nests too deep");
    };
    let mut ty = from
        .types
        .get(id)
        .ok_or_else(|| invariant("a type out of range"))?
        .clone();
    let name = |sym, into: &mut ModuleParts, m: &mut Meter| -> Result<_, Error> {
        let bytes = from
            .symbols
            .get(sym)
            .ok_or_else(|| invariant("a symbol out of range"))?;
        into.symbols.intern(bytes, m)
    };
    match &mut ty {
        Type::Vector { elem, .. } | Type::Array { elem, .. } => {
            *elem = bring(from, *elem, into, depth, m)?;
        }
        Type::Struct {
            fields, name: n, ..
        } => {
            for f in fields.iter_mut() {
                *f = bring(from, *f, into, depth, m)?;
            }
            if let Some(sym) = *n {
                *n = Some(name(sym, into, m)?);
            }
        }
        Type::OpaqueStruct { name: n } => {
            if let Some(sym) = *n {
                *n = Some(name(sym, into, m)?);
            }
        }
        Type::Function { ret, params, .. } => {
            *ret = bring(from, *ret, into, depth, m)?;
            for p in params.iter_mut() {
                *p = bring(from, *p, into, depth, m)?;
            }
        }
        _ => {}
    }
    Ok(into.types.intern(ty, m)?)
}

/// A callee as the stitched module sees it: its declaration and signature.
struct Stub {
    func: FuncId,
    params: Vec<TypeId>,
    /// Which parameters are arguments of the MSL signature (the others are padding).
    inputs: Vec<bool>,
    ret: TypeId,
}

fn declare(
    parts: &mut ModuleParts,
    name: &[u8],
    ret: TypeId,
    params: &[TypeId],
    body: Option<Body>,
    m: &mut Meter,
) -> Result<FuncId, Refusal> {
    let ty = parts.types.intern(
        Type::Function {
            ret,
            params: params.into(),
            vararg: false,
        },
        m,
    )?;
    let name = parts.symbols.intern(name, m)?;
    let f = Function::plain((name, ty), params.len(), body, m)?;
    Ok(parts.funcs.push(f, m)?)
}

fn stub(
    callee: &Decoded,
    symbol: &str,
    parts: &mut ModuleParts,
    m: &mut Meter,
) -> Result<Stub, Refusal> {
    let from = callee.module.parts();
    let visible = callee.abi.visible_functions.iter().find(|v| {
        from.funcs
            .get(v.func)
            .and_then(|f| from.symbols.get(f.name))
            == Some(symbol.as_bytes())
    });
    let Some(visible) = visible else {
        return refuse(format!("`{symbol}` is not a visible function"));
    };
    let ty = from.funcs.get(visible.func).map(|f| f.ty);
    let Some(Type::Function {
        ret,
        params,
        vararg: false,
    }) = ty.and_then(|t| from.types.get(t))
    else {
        return Err(invariant("a visible function without a function type").into());
    };
    let ret = bring(from, *ret, parts, 64, m)?;
    let mut types = Vec::with_capacity(params.len());
    for &p in params.iter() {
        types.push(bring(from, p, parts, 64, m)?);
    }
    let inputs = (0..types.len() as u32)
        .map(|i| {
            !visible
                .params
                .iter()
                .any(|p| p.param == i && p.kind == VisibleParamKind::Padding)
        })
        .collect();
    let name = format!("__tvk_stitch.{symbol}");
    let func = declare(parts, name.as_bytes(), ret, &types, None, m)?;
    Ok(Stub {
        func,
        params: types,
        inputs,
        ret,
    })
}

fn build(
    modules: &[Decoded],
    functions: &BTreeMap<String, usize>,
    graphs: &[Graph],
    m: &mut Meter,
) -> Result<Decoded, Refusal> {
    let Some(first) = modules.first() else {
        return refuse("no functions were given");
    };
    if graphs.is_empty() {
        return refuse("no function graph was given");
    }
    let origin = first.module.parts();
    if modules
        .iter()
        .any(|d| d.module.parts().data_layout != origin.data_layout)
    {
        return refuse("the functions have different data layouts");
    }
    let mut parts = ModuleParts {
        data_layout: origin.data_layout.clone(),
        ..ModuleParts::default()
    };
    if let Some(triple) = origin.triple.and_then(|s| origin.symbols.get(s)) {
        parts.triple = Some(parts.symbols.intern(triple, m)?);
    }
    let mut abi = AirAbi {
        entries: Vec::new(),
        function_constants: Vec::new(),
        static_samplers: Vec::new(),
        global_bindings: Vec::new(),
        visible_function_refs: Vec::new(),
        visible_functions: Vec::new(),
        core_image_kernels: Vec::new(),
        linkage_signature: None,
        structs: Vec::new(),
        ..first.abi.clone()
    };
    let void = parts.types.intern(Type::Void, m)?;
    let mut stubs: BTreeMap<&str, Stub> = BTreeMap::new();
    for (i, g) in graphs.iter().enumerate() {
        if functions.contains_key(&g.name) || graphs.iter().take(i).any(|o| o.name == g.name) {
            return refuse(format!("the name `{}` is used twice", g.name));
        }
        if g.nodes.is_empty() {
            return refuse(format!("`{}` has no function node", g.name));
        }
        // The signature: each argument's type is what the parameters it feeds take.
        let mut arguments: BTreeMap<u32, TypeId> = BTreeMap::new();
        for n in &g.nodes {
            m.tick(1)?;
            if !stubs.contains_key(n.function.as_str()) {
                let Some((name, &module)) = functions.get_key_value(&n.function) else {
                    return refuse(format!("function `{}` is missing", n.function));
                };
                let callee = modules
                    .get(module)
                    .ok_or_else(|| invariant("a module out of range"))?;
                let made = stub(callee, name, &mut parts, m)?;
                abi.visible_function_refs.push(VisibleFunctionRef {
                    target: VisibleTarget::Function(made.func),
                    symbol: VisibleSymbol(name.as_bytes().into()),
                });
                stubs.insert(name.as_str(), made);
            }
            let callee = stubs
                .get(n.function.as_str())
                .ok_or_else(|| invariant("a missing stub"))?;
            let takes: Vec<TypeId> = callee
                .params
                .iter()
                .zip(&callee.inputs)
                .filter_map(|(&t, &input)| input.then_some(t))
                .collect();
            if takes.len() != n.args.len() {
                return refuse(format!(
                    "`{}` takes {} arguments, the node gives {}",
                    n.function,
                    takes.len(),
                    n.args.len()
                ));
            }
            for (a, ty) in n.args.iter().zip(takes) {
                match *a {
                    Arg::Input(k) => {
                        if *arguments.entry(k).or_insert(ty) != ty {
                            return refuse(format!("argument {k} is used as two types"));
                        }
                    }
                    Arg::Node(from) => {
                        let gives = g
                            .nodes
                            .get(from as usize)
                            .and_then(|s| stubs.get(s.function.as_str()))
                            .map(|s| s.ret);
                        // A node listed later has no stub yet; the verifier checks its type.
                        if gives == Some(void) {
                            return refuse(format!("`{}` is given a void value", n.function));
                        }
                    }
                }
            }
        }
        let mut signature = Vec::with_capacity(arguments.len());
        for (want, (&k, &ty)) in arguments.iter().enumerate() {
            if k as usize != want {
                return refuse(format!(
                    "argument index {k} leaves argument {want} unused, so its type is unknown"
                ));
            }
            signature.push(ty);
        }

        let order = order(g, m)?;
        let mut body = Body::default();
        let start = body.next_inst()?;
        let mut values: Vec<Option<(Value, TypeId)>> = vec![None; g.nodes.len()];
        for at in order {
            let node = g.nodes.get(at).ok_or_else(|| invariant("a node"))?;
            let callee = stubs
                .get(node.function.as_str())
                .ok_or_else(|| invariant("a missing stub"))?;
            let mut given = node.args.iter();
            let mut args = Vec::with_capacity(callee.params.len());
            for (&ty, &input) in callee.params.iter().zip(&callee.inputs) {
                let value = if !input {
                    Value::Const(parts.consts.intern(
                        Constant {
                            ty,
                            value: Const::Undef,
                        },
                        m,
                    )?)
                } else {
                    match given.next() {
                        Some(&Arg::Input(k)) => Value::Arg(ArgIdx::new(k)),
                        Some(&Arg::Node(from)) => {
                            match values.get(from as usize).copied().flatten() {
                                Some((v, gives)) if gives == ty => v,
                                _ => {
                                    return refuse(format!(
                                        "`{}` is given a value of another type",
                                        node.function
                                    ));
                                }
                            }
                        }
                        None => return Err(invariant("an argument count").into()),
                    }
                };
                args.push(value);
            }
            let id = body.push_inst(
                Inst {
                    ty: callee.ret,
                    kind: InstKind::call(Callee::Direct(callee.func), args),
                },
                m,
            )?;
            if let Some(slot) = values.get_mut(at) {
                *slot = Some((Value::Inst(id), callee.ret));
            }
        }
        let output = match g.output {
            None => None,
            Some(n) => match values.get(n as usize).copied().flatten() {
                Some((v, ty)) if ty != void => Some((v, ty)),
                Some(_) => return refuse(format!("`{}` returns a void node", g.name)),
                None => return refuse(format!("`{}` names a node it does not have", g.name)),
            },
        };
        body.push_inst(
            Inst {
                ty: void,
                kind: InstKind::Ret(output.map(|(v, _)| v)),
            },
            m,
        )?;
        body.push_block(start, None, m)?;
        let ret = output.map_or(void, |(_, ty)| ty);
        let func = declare(&mut parts, g.name.as_bytes(), ret, &signature, Some(body), m)?;
        if let Some(f) = parts.funcs.get_mut(func) {
            // An exported function, not a helper.
            f.linkage = Default::default();
        }
        abi.visible_functions.push(VisibleFunction {
            func,
            params: (0..signature.len() as u32)
                .map(|param| VisibleParam {
                    param,
                    kind: VisibleParamKind::Input {
                        type_name: None,
                        name: None,
                    },
                })
                .collect(),
            outputs: output
                .map(|_| VisibleOutput { type_name: None })
                .into_iter()
                .collect(),
            stitching: None,
            name: DiagName::new(g.name.as_str()),
        });
    }
    let module = Module::new(parts, m)?;
    Ok(Decoded::of(module, abi))
}

#[cfg(test)]
#[path = "stitch_tests.rs"]
mod tests;
