"""Check benchmark correctness and output without a speed threshold."""
import json
from pathlib import Path
import runpy
import statistics
import subprocess
import sys
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
BENCH = TOP / "tests/perf/bench_build_order.py"
bench = runpy.run_path(str(BENCH))


class BuildOrderBenchmark(unittest.TestCase):
    def test_generated_graphs_and_actual_order(self):
        with mock.patch.object(subprocess, "Popen", side_effect=AssertionError("unexpected process")):
            order = bench["load_order"]()
            for shape, edges in (("chain", 15), ("layered", 16)):
                with self.subTest(shape=shape):
                    result = bench["measure"](order, shape, 16, 2)
                    self.assertEqual((result["shape"], result["nodes"], result["edges"]), (shape, 16, edges))
                    for key in ("cpu", "wall"):
                        samples = result[f"{key}_ns"]
                        self.assertEqual(len(samples), 2)
                        self.assertTrue(all(isinstance(n, int) and n >= 0 for n in samples))
                        self.assertEqual(result[f"median_{key}_ns"], statistics.median(samples))

    def test_invalid_results_are_rejected(self):
        graph = {"a": set(), "b": {"a"}}
        for result in ((["a", "a"], graph), (["b", "a"], graph),
                       (["a", "b"], {"a": set(), "b": set()})):
            with self.subTest(result=result), self.assertRaises(ValueError):
                bench["validate"](result, graph)

    def test_cli_output_and_bounds(self):
        result = subprocess.run([sys.executable, "-B", str(BENCH), "--size", "128", "--samples", "1"],
                                check=True, capture_output=True, text=True)
        report = json.loads(result.stdout)
        self.assertEqual(report["schema"], 1)
        self.assertEqual(report["samples"], 1)
        self.assertEqual([(r["shape"], r["nodes"]) for r in report["results"]],
                         [("chain", 128), ("layered", 128)])
        for args in (("--size", "1000000"), ("--samples", "8"), ("--samples", "0")):
            with self.subTest(args=args):
                result = subprocess.run([sys.executable, "-B", str(BENCH), *args],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 2)


if __name__ == "__main__":
    unittest.main()
