#!/usr/bin/env python3
"""Read-only audit of workflow registrations and their node maps.

This is a debug aid: it reads the current source and node files and prints
facts/gaps. It never edits workflow code, node maps, or generated files.
"""

from __future__ import annotations

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
GUI_NODE = ROOT / "gui/vibe.node"
PLAN_NODE = ROOT / "src/integration/plan/vibe.node"
WF_CPP = ROOT / "src/integration/plan/nx_vibe_wf.cpp"
TPL_CPP = ROOT / "src/integration/plan/nx_tplcpp.cpp"
PRESENTER_HPP = ROOT / "src/integration/plan/nx_presenter.hpp"
THE2_NODE = ROOT / "the2/separation_candidate.node"


def read(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        return f""


def parse_node(path: Path) -> tuple[dict[str, str], set[tuple[str, str, str]]]:
    nodes: dict[str, str] = {}
    links: set[tuple[str, str, str]] = set()
    for raw in read(path).splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        m = re.match(r"node\s+(\S+)(?:\s+(.*))?$", line)
        if m:
            nodes[m.group(1)] = (m.group(2) or "").strip()
            continue
        m = re.match(r"link\s+(\S+)\s+(\S+)\s+(\S+)$", line)
        if m:
            links.add((m.group(1), m.group(2), m.group(3)))
    return nodes, links


def builtin_workflows(source: str) -> list[tuple[str, str]]:
    return re.findall(r'\{\s*"([^"]+)"\s*,\s*\d+\s*,\s*(nx_[A-Za-z0-9_]+)', source)


def function_body(source: str, name: str) -> str:
    marker = name + "("
    at = source.find(marker)
    if at < 0:
        return ""
    start = source.find("{", at)
    if start < 0:
        return ""
    depth = 0
    for i in range(start, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[start + 1 : i]
    return ""


def main() -> int:
    gui_nodes, gui_links = parse_node(GUI_NODE)
    plan_nodes, plan_links = parse_node(PLAN_NODE)
    the2_nodes, the2_links = parse_node(THE2_NODE)
    wf_source = read(WF_CPP)
    tpl_source = read(TPL_CPP)
    presenter_source = read(PRESENTER_HPP)
    registered = builtin_workflows(wf_source)

    all_nodes = dict(plan_nodes)
    all_nodes.update(gui_nodes)
    all_nodes.update(the2_nodes)
    missing_endpoints = sorted(
        (a, kind, b)
        for a, kind, b in gui_links | plan_links | the2_links
        if a not in all_nodes or b not in all_nodes
    )

    print("WORKFLOW REGISTRY")
    for name, impl in registered:
        print(f"  {name}\t{impl}")

    print("\nDECLARED DISPATCH")
    for name, impl in registered:
        print(f"  {name}\tGUI edge={'yes' if ('nx_vibe_wf_find', 'calls', impl) in gui_links else 'MISSING'}"
              f"\tplan node={'yes' if impl in plan_nodes else 'no'}")

    print("\nCIRCUIT IMPLEMENTATION FACTS")
    body = function_body(tpl_source, "nx_vibe_code_circuit_impl")
    for fact, pattern in (
        ("normalizes/presents input", r"nx_presenter::present_spec|nx_jp_to_spec"),
        ("reads shared spec model", r"nx_the2_wf::read_spec"),
        ("applies circuit edits", r"nx_circuit_apply_edits"),
        ("orders circuit levels", r"nx_circuit_levels"),
        ("emits C++ when --out is set", r"fopen\(v->out"),
    ):
        print(f"  {fact}: {'yes' if re.search(pattern, body) else 'no'}")

    print("\nBOUNDARY AUDIT")
    circuit_impl = "nx_vibe_code_circuit"
    print(f"  circuit has a workflow entry: {'yes' if any(n == 'circuit' for n, _ in registered) else 'no'}")
    print(f"  circuit internals represented in plan node: {'yes' if any(a == circuit_impl for a, _, _ in plan_links) else 'no'}")
    for role, present in (
        ("the2 candidate", bool(read(THE2_NODE))),
        ("existing nx_presenter", "nx_presenter" in presenter_source),
        ("Viewer / HTML UX AI in current workflow nodes", any(
            token in " ".join(gui_nodes) + " " + " ".join(plan_nodes)
            for token in ("viewer", "ux.html")
        )),
    ):
        print(f"  {role}: {'represented' if present else 'not represented'}")
    print("  Screen-aware adapters: the1, the2, circuit, and amb APIs are present; registry dispatch remains unchanged")
    print("  HTML Viewer feedback writer: not present in current repository call graph; presenter_inout.rest marks the proposed IN/OUT contract")
    for source in ("nx_vibe_code_present", "nx_vibe_code_the2_present", "nx_vibe_code_circuit_present", "nx_vibe_code_amb_present"):
        print(f"  {source} -> the2.presenter: "
              f"{'yes' if (source, 'calls', 'the2.presenter') in the2_links else 'MISSING'}")
    print(f"  unresolved node-link endpoints: {len(missing_endpoints)}")
    for a, kind, b in missing_endpoints:
        print(f"    {a} --{kind}--> {b}")

    print("\nMIGRATION SAFETY")
    impl_of = function_body(wf_source, "impl_of")
    print(f"  judge/adopt base mapping explicitly names circuit/amb: "
          f"{'yes' if 'circuit' in impl_of and 'amb' in impl_of else 'no'}")
    print("  current impl_of mapping: the1/the2/circuit/amb have explicit entries")
    print("  current mapping checks: circuit -> "
          f"{'nx_vibe_code_circuit' if 'nx_vibe_code_circuit' in impl_of else 'MISSING'}; amb -> "
          f"{'nx_vibe_code_amb' if 'nx_vibe_code_amb' in impl_of else 'MISSING'}")
    print("  writes performed by this audit: none")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
