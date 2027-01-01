"""Opt-in benchmark of buildall's dependency ordering, with generated DAGs.

Run: python3 -B tests/perf/bench_build_order.py [--size 128|512|1024] [--samples 5]
Only the order() function is measured. No recipe parsing, package builds,
repository access, or host configuration changes are needed.
"""
import argparse
import json
from pathlib import Path
import runpy
import statistics
import sys
import time
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
SIZES = (128, 512, 1024)
SHAPES = ("chain", "layered")


def load_order():
    # Prevent buildall's CLI main from creating directories or loading recipes.
    sys.path.insert(0, str(TOP / "tools/lib"))
    import andesite
    with mock.patch.object(andesite, "main"):
        return runpy.run_path(str(TOP / "tools/buildall"))["order"]


def make_graph(shape, size):
    names = [f"pkg-{i:04d}" for i in range(size)]
    graph = {}
    for i, name in enumerate(names):
        hard, soft = set(), set()
        if shape == "chain":
            if i:
                hard.add(names[i - 1])
        elif shape == "layered":
            # Eight-wide layers, each node depending on two previous-layer nodes.
            if i >= 8:
                hard.add(names[i - 8])
                soft.add(names[(i // 8 - 1) * 8 + (i % 8 + 1) % 8])
        else:
            raise ValueError("unknown graph shape")
        graph[name] = (hard, soft)
    return graph


def validate(result, expected):
    seq, edges = result
    positions = {name: i for i, name in enumerate(seq)}
    if len(seq) != len(expected) or positions.keys() != expected.keys():
        raise ValueError("order does not contain every node exactly once")
    if edges != expected:
        raise ValueError("acyclic graph lost or changed dependency edges")
    if any(positions[dep] >= positions[name] for name, deps in edges.items() for dep in deps):
        raise ValueError("order placed a package before its dependency")


def measure(order, shape, size, samples):
    graph = make_graph(shape, size)
    original = {name: (hard.copy(), soft.copy()) for name, (hard, soft) in graph.items()}
    expected = {name: hard | soft for name, (hard, soft) in original.items()}
    # Warm up once; graph construction and correctness checks are not timed.
    validate(order(graph, []), expected)
    if graph != original:
        raise ValueError("order mutated its input graph")
    wall, cpu = [], []
    for _ in range(samples):
        before_wall = time.perf_counter_ns()
        before_cpu = time.process_time_ns()
        result = order(graph, [])
        cpu.append(time.process_time_ns() - before_cpu)
        wall.append(time.perf_counter_ns() - before_wall)
        validate(result, expected)
        if graph != original:
            raise ValueError("order mutated its input graph")
        del result
    return {
        "shape": shape, "nodes": size, "edges": sum(map(len, expected.values())),
        "wall_ns": wall, "cpu_ns": cpu,
        "median_wall_ns": statistics.median(wall), "median_cpu_ns": statistics.median(cpu),
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--size", type=int, choices=SIZES,
                        help="measure only this graph size (default: all three)")
    parser.add_argument("--samples", type=int, choices=range(1, 8), default=5,
                        help="timed iterations per workload (default: 5)")
    args = parser.parse_args(argv)
    order = load_order()
    report = {
        "schema": 1, "python": sys.version.split()[0], "samples": args.samples,
        "results": [measure(order, shape, size, args.samples)
                    for size in ((args.size,) if args.size else SIZES) for shape in SHAPES],
    }
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
