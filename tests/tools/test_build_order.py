"""Check ordered dependency waves, runtime cycle cuts and named priorities."""
import ast
from pathlib import Path
import types
import unittest

TOP = Path(__file__).resolve().parents[2]


class OrderError(Exception):
    pass


def load_order(warnings):
    # Load only the pure definition, never the buildall command's entry point.
    source = ast.parse((TOP / "tools/buildall").read_text())
    node = next(n for n in source.body if isinstance(n, ast.FunctionDef) and n.name == "order")
    ns = {"andesite": types.SimpleNamespace(Error=OrderError, warn=warnings.append)}
    exec(compile(ast.Module(body=[node], type_ignores=[]), "<order>", "exec"), ns)
    return ns["order"]


def deps(hard=(), soft=()):
    return set(hard), set(soft)


class BuildOrder(unittest.TestCase):
    def setUp(self):
        self.warnings = []
        self.order = load_order(self.warnings)

    def check_order(self, graph, roots, expected_order, expected_edges=None):
        original = {n: (h.copy(), s.copy()) for n, (h, s) in graph.items()}
        seq, edges = self.order(graph, roots)
        self.assertEqual(seq, expected_order)
        if expected_edges is None:
            expected_edges = {n: (h | s) & graph.keys() for n, (h, s) in graph.items()}
        self.assertEqual(edges, expected_edges)
        self.assertEqual(graph, original)
        positions = {n: i for i, n in enumerate(seq)}
        self.assertEqual(len(positions), len(graph))
        for n, dependencies in edges.items():
            for dep in dependencies:
                self.assertLess(positions[dep], positions[n])

    def test_sorted_dependency_waves_not_global_ready_heap(self):
        graph = {
            "a": deps(["z"]),
            "z": deps(),
            "b": deps(),
            "c": deps(["a"], ["b", "missing"]),
            "d": deps(["c"]),
        }
        self.check_order(graph, [], ["b", "z", "a", "c", "d"])
        self.assertEqual(self.warnings, [])

    def test_shared_dependencies_and_named_root_priorities(self):
        graph = {
            "alpha": deps(["shared"], ["bridge"]),
            "beta": deps(["shared"]),
            "bridge": deps(["shared"]),
            "shared": deps(),
            "free": deps(),
        }
        self.check_order(graph, [], ["free", "shared", "beta", "bridge", "alpha"])
        self.check_order(graph, ["alpha", "beta"], ["shared", "bridge", "alpha", "beta", "free"])
        self.check_order(graph, ["beta", "alpha"], ["shared", "beta", "bridge", "alpha", "free"])
        self.assertEqual(self.warnings, [])

    def test_runtime_cycle_cut_after_finished_prerequisite(self):
        graph = {
            "base": deps(),
            "a": deps(["base"], ["b"]),
            "b": deps(["a"]),
            "aa-dependent": deps(["a"]),
        }
        expected = {n: h | s for n, (h, s) in graph.items()}
        expected["a"] = {"base"}  # retain the finished hard edge
        self.check_order(graph, [], ["base", "a", "aa-dependent", "b"], expected)
        self.assertEqual(self.warnings, ["dependency cycle: building a before b"])
        self.warnings.clear()
        self.check_order(graph, ["b"], ["base", "a", "b", "aa-dependent"], expected)
        self.assertEqual(self.warnings, ["dependency cycle: building a before b"])

    def test_multiple_cycles_preserve_tie_break_and_avoid_cutting_dependents(self):
        graph = {
            "z": deps(soft=["y"]),
            "a": deps(["b"]),
            "b": deps(soft=["a"]),
            "y": deps(soft=["z"]),
            "dependent": deps(soft=["a", "y"]),
        }
        expected = {n: h | s for n, (h, s) in graph.items()}
        expected["b"] = set()
        expected["y"] = set()
        self.check_order(graph, [], ["b", "a", "y", "dependent", "z"], expected)
        self.assertEqual(self.warnings, ["dependency cycle: building b before a",
                                         "dependency cycle: building y before z"])

    def test_hard_cycle_error_and_empty_graph(self):
        self.check_order({}, [], [])
        with self.assertRaisesRegex(OrderError, "^dependency cycle through makedepends among: a b$"):
            self.order({"a": deps(["b"]), "b": deps(["a"]), "ready": deps()}, [])
        self.assertEqual(self.warnings, [])

    def test_self_cycle_does_not_decrement_twice(self):
        graph = {"a": deps(soft=["a"]), "b": deps(["a"])}
        self.check_order(graph, [], ["a", "b"], {"a": set(), "b": {"a"}})
        self.assertEqual(self.warnings, ["dependency cycle: building a before a"])


if __name__ == "__main__":
    unittest.main()
