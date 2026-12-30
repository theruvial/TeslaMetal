//! What a stitched function's body calls, in which order, with which values. The callees are
//! the hand-written AIR of the layer's tests (`metal/tests/stitch_library.ll`).

use super::*;
use crate::budget::{Budget, Meter};
use crate::ir::{Callee, Idx, InstKind, Value};

const LIBRARY: &[u8] = include_bytes!("../../../../metal/tests/stitch_library.air");

fn node(function: &str, args: &[Arg], after: &[u32]) -> Node {
    Node {
        function: function.into(),
        args: args.to_vec(),
        after: after.to_vec(),
    }
}

/// The stitched body as one line per instruction: the callee, then `aN` for an argument of the
/// stitched function and `vN` for the value of the Nth instruction.
fn body(nodes: Vec<Node>, output: Option<u32>) -> Vec<String> {
    let functions = ["st_add", "st_sub", "st_store", "st_double", "st_load"].map(|n| (n, 0));
    let graph = Graph {
        name: "made".into(),
        nodes,
        output,
    };
    let code = encode(&[LIBRARY], &functions, &[graph]);
    let mut m = Meter::new(&Budget::standard());
    let d = crate::decode(&code, &mut m).unwrap();
    let show = |v: &Value| match *v {
        Value::Arg(a) => format!("a{}", a.index()),
        Value::Inst(i) => format!("v{}", i.index()),
        Value::Const(_) => "const".into(),
    };
    let made = d.module.func(d.abi.visible_functions[0].func).unwrap();
    let insts = &made.body.as_ref().unwrap().insts;
    insts
        .values()
        .map(|i| match &i.kind {
            InstKind::Call(call) => {
                let Callee::Direct(f) = call.callee else {
                    panic!("not a direct call")
                };
                let name = d.module.func(f).and_then(|f| d.module.symbols().get(f.name));
                let name = String::from_utf8_lossy(name.unwrap()).replace("__tvk_stitch.", "");
                let args: Vec<String> = call.args.iter().map(show).collect();
                format!("{name} {}", args.join(" "))
            }
            InstKind::Ret(v) => format!("ret {}", v.as_ref().map(show).unwrap_or_default()),
            other => panic!("{other:?}"),
        })
        .collect()
}

#[test]
fn a_chain_calls_each_node_after_the_one_it_takes_from() {
    let nodes = vec![
        node("st_sub", &[Arg::Node(1), Arg::Input(0)], &[]),
        node("st_add", &[Arg::Input(0), Arg::Input(1)], &[]),
    ];
    assert_eq!(body(nodes, Some(0)), ["st_add a0 a1", "st_sub v0 a0", "ret v1"]);
}

#[test]
fn a_node_used_twice_in_a_diamond_is_called_once() {
    let nodes = vec![
        node("st_add", &[Arg::Input(0), Arg::Input(0)], &[]),
        node("st_add", &[Arg::Node(0), Arg::Input(0)], &[]),
        node("st_sub", &[Arg::Node(0), Arg::Node(0)], &[]),
        node("st_sub", &[Arg::Node(1), Arg::Node(2)], &[]),
    ];
    let expected = ["st_add a0 a0", "st_add v0 a0", "st_sub v0 v0", "st_sub v1 v2", "ret v3"];
    assert_eq!(body(nodes, Some(3)), expected);
}

#[test]
fn control_dependencies_come_first_and_a_graph_may_have_no_output_node() {
    let nodes = vec![
        node("st_double", &[Arg::Input(0)], &[1]),
        node("st_store", &[Arg::Input(0), Arg::Input(1)], &[]),
    ];
    let expected = ["st_store a0 a1", "st_double a0", "ret "];
    assert_eq!(body(nodes, None), expected);
}

#[test]
fn a_node_nothing_uses_is_still_called() {
    let nodes = vec![
        node("st_add", &[Arg::Input(0), Arg::Input(0)], &[]),
        node("st_sub", &[Arg::Input(0), Arg::Input(0)], &[]),
    ];
    assert_eq!(body(nodes, Some(0)), ["st_add a0 a0", "st_sub a0 a0", "ret v0"]);
}

#[test]
fn a_truncated_stitched_module_is_refused() {
    let graph = Graph {
        name: "made".into(),
        nodes: vec![node("st_double", &[Arg::Input(0)], &[])],
        output: None,
    };
    let code = encode(&[LIBRARY], &[("st_double", 0)], &[graph]);
    let mut m = Meter::new(&Budget::standard());
    for len in [MAGIC.len(), MAGIC.len() + 6, code.len() - 3] {
        assert!(decode(&code[..len], &mut m).is_err(), "{len}");
    }
}
