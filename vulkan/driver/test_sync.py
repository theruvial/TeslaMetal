"""Run the driver callbacks and queue path against a deterministic TVK1 fence."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
MESA = HERE.parent / "mesa"
BIN = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))


class Sync(unittest.TestCase):
    def test_sync_and_submit(self):
        with tempfile.TemporaryDirectory(dir=HERE) as directory:
            tmp = Path(directory)
            (tmp / "util").mkdir()
            (tmp / "util/macros.h").write_text("#define MUST_CHECK\n")
            (tmp / "util/os_time.h").touch()
            (tmp / "vk_device.h").touch()
            # Compile the actual queue functions without pulling in the shader compiler.
            source = (HERE / "tvk_device.c").read_text(encoding="utf8")
            private = (HERE / "tvk_private.h").read_text(encoding="utf8")
            self.assertLess(source.index("simple_mtx_init(&dev->txc_lock"),
                            source.index("dev->null_tsc = tvk_default_tsc(dev)"))
            ib = private.index("struct tvk_cmd_ib {")
            (tmp / "queue.inc").write_text(
                private[ib:private.index("};", ib)+2] + "\n" +
                source[source.index("#define TVK_RING_SIZE"):source.index("/* TVK_DEBUG_VOLCAR")] +
                source[source.index("static VkResult\ntvk_queue_submit("):source.index("static VkResult tvk_setup_copy")],
                encoding="utf8")
            exe = tmp / "checks.exe"
            cc = BIN / "clang.exe"
            env = dict(os.environ, TMP=directory, TEMP=directory, TMPDIR=directory)
            subprocess.run([cc if cc.exists() else shutil.which("clang") or "cc",
                            "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-I", tmp, "-I", MESA / "src/vulkan/runtime", "-I", MESA / "include",
                            "-I", HERE.parent / "backend", HERE / "checks/sync.c", "-o", exe],
                           env=env, cwd=tmp, timeout=45, check=True)
            for case in ("binary", "timeline", "future", "deadline", "bounded", "recover", "wake", "submit", "failure", "growth", "grow_indices", "publication",
                         "test_texture_tables_are_named_only_after_a_write",
                         "test_one_big_batch_leaves_the_next_ones_small",
                         "test_long_push_continues_without_an_intermediate_fence",
                         "test_refusal_only_fails_one_recording", "test_refusal_after_a_put_stays_terminal"):
                with self.subTest(case=case):
                    subprocess.run([exe, case], cwd=tmp, timeout=5, check=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
