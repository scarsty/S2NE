"""Inspect C/C++ syntax trees without modifying valid single-level conditionals."""

import json
from pathlib import Path

from tree_sitter import Language, Parser
import tree_sitter_cpp


def nodes(root):
    pending = [root]
    while pending:
        node = pending.pop()
        yield node
        pending.extend(reversed(node.children))


parser = Parser(Language(tree_sitter_cpp.language()))
for expression, expected in (
    (b"a ? b : c", 0),
    (b"(a ? b : c) ? d : e", 1),
    (b"a ? (b ? c : d) : e", 1),
    (b"a ? b :\n(c ? d : e)", 1),
):
    test = parser.parse(b"void test(){ consume(" + expression + b"); }")
    count = 0
    for node in nodes(test.root_node):
        if node.type != "conditional_expression":
            continue
        parent = node.parent
        while parent and parent.type != "conditional_expression":
            parent = parent.parent
        count += int(parent is not None)
    if test.root_node.has_error or count != expected:
        raise RuntimeError("Conditional-expression AST self-test failed")
project = Path(__file__).resolve().parent.parent
extensions = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl"}
report = {"files": 0, "conditionals": 0, "nested": [], "recovered": [], "unresolved": [], "parse_errors": 0}
for directory in ("src",):
    for path in sorted((project / directory).rglob("*")):
        if path.suffix.lower() not in extensions:
            continue
        report["files"] += 1
        source = path.read_bytes()
        tree = parser.parse(source)
        for node in nodes(tree.root_node):
            report["parse_errors"] += int(node.type == "ERROR" or node.is_missing)
            if node.type in ("preproc_arg", "ERROR") and not node.children and b"?" in source[node.start_byte:node.end_byte]:
                report["unresolved"].append({"file": str(path.relative_to(project)), "line": node.start_point.row + 1,
                                             "reason": "Opaque macro/error leaf contains question mark"})
            if node.type == "conditional_expression":
                report["conditionals"] += 1
                parent = node.parent
                while parent and parent.type != "conditional_expression":
                    parent = parent.parent
                if parent:
                    report["nested"].append({"file": str(path.relative_to(project)), "line": node.start_point.row + 1,
                                             "column": node.start_point.column + 1, "outer_line": parent.start_point.row + 1})
            if node.type != "?" or node.parent.type == "conditional_expression":
                continue
            # Recover aggregate-initializer parser errors by parsing the entire physical
            # statement as an expression list. Preserve every operand and parenthesis.
            begin = source.rfind(b";", 0, node.start_byte) + 1
            end = source.find(b";", node.end_byte)
            fragment = source[begin:end]
            brace = fragment.find(b"push_back({")
            if brace >= 0 and fragment.rstrip().endswith(b"});"):
                fragment = fragment[brace + len(b"push_back({"):].rstrip()[:-3]
            elif brace >= 0 and fragment.rstrip().endswith(b"})"):
                fragment = fragment[brace + len(b"push_back({"):].rstrip()[:-2]
            else:
                report["unresolved"].append({"file": str(path.relative_to(project)), "line": node.start_point.row + 1})
                continue
            recovered = parser.parse(b"void scan(){ consume(" + fragment + b"); }")
            entry = {"file": str(path.relative_to(project)), "line": node.start_point.row + 1,
                     "expression": fragment.decode("utf-8"), "nested": 0}
            for item in nodes(recovered.root_node):
                if item.type != "conditional_expression":
                    continue
                parent = item.parent
                while parent and parent.type != "conditional_expression":
                    parent = parent.parent
                entry["nested"] += int(parent is not None)
            if recovered.root_node.has_error:
                report["unresolved"].append(entry)
            else:
                report["recovered"].append(entry)
                if entry["nested"]:
                    report["nested"].append(entry)

print(json.dumps(report, ensure_ascii=False, indent=2))
raise SystemExit(bool(report["nested"] or report["unresolved"]))
