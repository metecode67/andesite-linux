import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[2] / "src/cross/interpreter.c"


@unittest.skipUnless(os.uname().machine == "x86_64" and os.geteuid(), "unprivileged x86-64")
class InterpreterTest(unittest.TestCase):
    def test_kernel_dispatch(self):
        with tempfile.TemporaryDirectory() as folder:
            tmp = Path(folder)
            dispatch = tmp / "dispatch"
            dispatch.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
            dispatch.chmod(0o755)
            loader = tmp / "bridge.so"
            binary = tmp / "my app"
            subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-fPIC",
                            "-nostdlib", "-fno-stack-protector", "-ffreestanding",
                            "-shared", "-Wl,-e,_start,-z,defs,-z,noexecstack",
                            f'-DDISPATCH="{dispatch}"', SOURCE, "-o", loader], check=True)
            subprocess.run(["cc", "-x", "c", "-", "-Wl,--dynamic-linker=" + str(loader),
                            "-o", binary], input=b"int main(void) {return 1;}", check=True)
            result = subprocess.check_output([binary, "a b", "$x", "--test"], text=True)
            self.assertEqual(result.splitlines(), ["direct", str(binary), str(binary),
                                                   "a b", "$x", "--test"])
            dispatch.unlink()
            self.assertEqual(subprocess.run([binary], capture_output=True).returncode, 126)


if __name__ == "__main__":
    unittest.main()
