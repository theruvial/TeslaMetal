"""Tesla fixed-bindings fixture runner (metal2vulkan-tesla, tests-tesla).

Runs the public AIR fixtures through THIS tree's translator binary, once in the
upstream mode and once with --tesla-fixed-bindings, judging every output exactly
as tests/translator/run.py judges its upstream column (SPIRV-Tools validation
through spvval + tests/translator/check_spirv.py's 320M fit rules). It reuses
run.py's own entry enumeration and upstream invocation by importing it; it does
not modify anything in tests/translator.

Also runs the two boundary fixtures in this folder: tesla_tex15.ll (15 texture
slots: must compile, validate and fit in the mode — 15 declared plus the
buffer-address table's unit is exactly the 16-unit stage budget) and
tesla_tex16.ll (16 texture slots: must be refused in the mode, with the
per-stage sampled-image limit as the reason, never silently truncated).

Environment:
  TRANSLATOR_SCRATCH  scratch root (holds target-tesla/, target-val/, out/)
  TESLA_CLI           translator binary (default: $TRANSLATOR_SCRATCH/target-tesla/release/metal2vulkan.exe)
  TESLA_VALIDATOR     spvval binary   (default: $TRANSLATOR_SCRATCH/target-val/release/spvval.exe)

Writes tesla-results.csv beside this file's scratch out dir and prints a table.
Exit code 0 only if every expectation holds.
"""
import importlib.util
import os
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
PROJECT = HERE.parents[2]
SCRATCH = pathlib.Path(os.environ.get(
    "TRANSLATOR_SCRATCH", "tesla-scratch"))
CLI = pathlib.Path(os.environ.get("TESLA_CLI", SCRATCH / r"target-tesla\release\metal2vulkan.exe"))
VALIDATOR = pathlib.Path(os.environ.get("TESLA_VALIDATOR", SCRATCH / r"target-val\release\spvval.exe"))

os.environ["TRANSLATOR_SCRATCH"] = str(SCRATCH)
spec = importlib.util.spec_from_file_location(
    "translator_run", PROJECT / r"tests\translator\run.py")
tr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tr)
tr.UP_CLI = CLI
tr.VALIDATOR = VALIDATOR
tr.OUT = SCRATCH / "out-tesla"
tr.OUT.mkdir(parents=True, exist_ok=True)

_orig_run = tr.run
TESLA = {"on": False}


def patched_run(command, **extra):
    command = [str(c) for c in command]
    if TESLA["on"] and command and command[0] == str(CLI) \
            and "--tesla-fixed-bindings" not in command:
        command = command + ["--tesla-fixed-bindings"]
    return _orig_run(command, **extra)


tr.run = patched_run


def all_entries():
    for group, root, file, wanted, partners in tr.FILES:
        path = root / file
        text = path.read_text(encoding="utf-8")
        for stage, name, node in tr.entries(text):
            if wanted and name not in wanted:
                continue
            partner = partners.get(name, partners.get("*"))
            yield group, path, text, stage, name, node, partner


def run_all():
    rows = []
    for group, path, text, stage, name, node, partner in all_entries():
        base = tr.OUT / name
        ll = tr.OUT / (name + ".ll")
        ll.write_text(tr.project(text, stage, node), encoding="utf-8", newline="\n")
        answer = tr.upstream(path, text, stage, name, node, partner, base)
        rows.append({"group": group, "entry": name, "stage": stage, **answer})
    return rows


def boundary(name):
    path = HERE / "fixtures" / (name + ".ll")
    text = path.read_text(encoding="utf-8")
    found = [(s, n, nd) for s, n, nd in tr.entries(text) if n == name]
    assert len(found) == 1, (name, found)
    stage, _, node = found[0]
    base = tr.OUT / name
    return tr.upstream(path, text, stage, name, node, None, base)


def main():
    failures = []
    for tool in (CLI, VALIDATOR, pathlib.Path(tr.LLVM_AS)):
        if not tool.exists():
            sys.exit("missing %s (build first)" % tool)
    results = {}
    for mode in ("upstream", "tesla"):
        TESLA["on"] = mode == "tesla"
        for stale in tr.OUT.glob("*.spv"):
            stale.unlink()
        results[mode] = run_all()
        b15 = boundary("tesla_tex15")
        b16 = boundary("tesla_tex16")
        results[mode + ":tex15"] = b15
        results[mode + ":tex16"] = b16
        mine = results[mode]
        print("%s: entries %d translated %d fits %d" % (
            mode, len(mine), sum(r["translated"] for r in mine),
            sum(bool(r["fits"]) for r in mine)))
        print("%s tex15: %s  tex16: %s" % (mode, b15, b16))

    up, te = results["upstream"], results["tesla"]
    upmap = {r["entry"]: r for r in up}
    temap = {r["entry"]: r for r in te}
    print("\n%-28s %-8s | %-22s | %-22s" % ("entry", "stage", "upstream", "tesla"))
    for name in upmap:
        u, t = upmap[name], temap[name]
        def cell(r):
            if not r["translated"]:
                return "refused: " + r["why"][:60]
            return "fits" if r["fits"] else "NO: " + r["why"][:60]
        print("%-28s %-8s | %-22s | %-22s" % (name, u["stage"], cell(u), cell(t)))
        # no regressions: whatever fit upstream must fit in tesla mode
        if u["fits"] and not t["fits"]:
            failures.append("REGRESSION %s: fit upstream, not in tesla mode (%s)"
                            % (name, t["why"]))
        # translated output must be valid SPIR-V in both modes
        for mode_name, r in (("upstream", u), ("tesla", t)):
            if r["translated"] and not r["valid"]:
                failures.append("INVALID %s (%s): %s" % (name, mode_name, r["why"]))
    # the boundary fixtures
    t15, t16 = results["tesla:tex15"], results["tesla:tex16"]
    # 15 textures must COMPILE, VALIDATE and FIT in the mode (upstream refuses
    # them with RuntimeDescriptorArray): the fixed array is 15 wide and the
    # fit checker's texture-unit accounting adds the physical-address table's
    # unit — the driver's global-memory texture takes one of the 16 units —
    # for exactly 16, the stage budget.
    if not (t15["translated"] and t15["valid"]):
        failures.append("tesla_tex15 must compile and validate in tesla mode: %s" % t15)
    elif not t15["fits"]:
        failures.append("tesla_tex15 must FIT in tesla mode (15 + address table = 16): %s" % t15)
    if t16["translated"]:
        failures.append("tesla_tex16 must be REFUSED in tesla mode, was translated: %s" % t16)
    elif "MaxPerStageDescriptorSampledImages" not in t16["why"] \
            and "sampled" not in t16["why"].lower():
        failures.append("tesla_tex16 refusal must name the sampled-image limit: %s" % t16["why"])
    print("\nFAILURES:" if failures else "\nALL EXPECTATIONS HOLD")
    for f in failures:
        print(" -", f)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
