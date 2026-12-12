#!/usr/bin/env python3
"""Test and verification fixture: inspect generated GNU89 C control structure."""

from __future__ import annotations

import pathlib
import sys


API = {
    "facio_init",
    "facio_reset",
    "facio_submit",
    "facio_run",
    "facio_read_frame",
    "facio_last_fault",
}
FORBIDDEN = {"for", "while", "do", "switch", "break", "continue"}
MEMORY_CALLS = {"memcpy", "memmove", "memset"}


def identifiers(source: str) -> list[str]:
    tokens: list[str] = []
    index = 0
    while index < len(source):
        char = source[index]
        following = source[index + 1] if index + 1 < len(source) else ""
        if char.isspace():
            index += 1
            continue
        if char == "#" and (index == 0 or source[:index].endswith("\n")):
            index = source.find("\n", index)
            if index < 0:
                break
            continue
        if char == "/" and following == "/":
            index = source.find("\n", index + 2)
            if index < 0:
                break
            continue
        if char == "/" and following == "*":
            end = source.find("*/", index + 2)
            if end < 0:
                raise ValueError("unterminated C comment")
            index = end + 2
            continue
        if char in {'"', "'"}:
            quote = char
            index += 1
            while index < len(source):
                if source[index] == "\\":
                    index += 2
                elif source[index] == quote:
                    index += 1
                    break
                else:
                    index += 1
            else:
                raise ValueError("unterminated C literal")
            tokens.append("LITERAL")
            continue
        if char.isalpha() or char == "_":
            end = index + 1
            while end < len(source) and (source[end].isalnum() or source[end] == "_"):
                end += 1
            tokens.append(source[index:end])
            index = end
            continue
        tokens.append(char)
        index += 1
    return tokens


def verify_source(source: str) -> None:
    marker = "#ifndef FACIO_DECLARATIONS_ONLY"
    if source.count(marker) != 1:
        raise ValueError("missing or repeated implementation guard")
    tokens = identifiers(source.split(marker, 1)[1])
    forbidden = FORBIDDEN.intersection(tokens)
    if forbidden:
        raise ValueError(f"forbidden C control token: {sorted(forbidden)}")
    definitions: list[str] = []
    depth = 0
    for index, token in enumerate(tokens):
        if token == "if":
            if index + 1 >= len(tokens) or tokens[index + 1] != "(":
                raise ValueError("malformed conditional branch")
            parens = 1
            after = index + 2
            while after < len(tokens) and parens:
                if tokens[after] == "(":
                    parens += 1
                elif tokens[after] == ")":
                    parens -= 1
                after += 1
            if parens or after >= len(tokens) or tokens[after] != "goto":
                raise ValueError("conditional branch must use goto")
        if token == "{":
            if depth == 0:
                if index == 0 or tokens[index - 1] != ")":
                    raise ValueError("non-function top-level block")
                parens = 1
                start = index - 2
                while start >= 0 and parens:
                    if tokens[start] == ")":
                        parens += 1
                    elif tokens[start] == "(":
                        parens -= 1
                    start -= 1
                if parens or start < 0:
                    raise ValueError("malformed function definition")
                definitions.append(tokens[start])
            depth += 1
        elif token == "}":
            depth -= 1
            if depth < 0:
                raise ValueError("unmatched closing brace")
        elif (depth > 0 and index + 1 < len(tokens) and
              (token[0].isalpha() or token[0] == "_") and
              tokens[index + 1] == "("):
            if token != "if":
                raise ValueError(f"generated function call or control form: {token}")
        if token in MEMORY_CALLS or token.startswith("__builtin_"):
            raise ValueError(f"memory operation token: {token}")
    if depth != 0:
        raise ValueError("unmatched opening brace")
    if len(definitions) != len(API) or set(definitions) != API:
        raise ValueError(f"unexpected generated functions: {definitions}")


def self_test() -> None:
    baseline = "#ifndef FACIO_DECLARATIONS_ONLY\n" + "\n".join(
        f"void {name}(void) {{ if (1) goto done; done: return; }}"
        for name in sorted(API)
    )
    verify_source(baseline + " /* while memcpy */\n")
    for insertion in ("for (;;) {}", "memset(x, 0, 1);", "void helper(void) {}"):
        try:
            verify_source(baseline + insertion)
        except ValueError:
            pass
        else:
            raise AssertionError(f"validator accepted {insertion}")
    try:
        verify_source(baseline.replace("if (1) goto done;", "if (1) return;", 1))
    except ValueError:
        pass
    else:
        raise AssertionError("validator accepted a conditional return")


def main() -> int:
    if len(sys.argv) == 2 and sys.argv[1] == "--self-test":
        self_test()
        return 0
    if len(sys.argv) < 2:
        print("usage: verify_gnu89_structure.py <generated.c>...", file=sys.stderr)
        return 2
    for name in sys.argv[1:]:
        try:
            verify_source(pathlib.Path(name).read_text(encoding="utf-8"))
        except ValueError as error:
            print(f"{name}: {error}", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
