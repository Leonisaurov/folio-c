#!/usr/bin/env python3
"""Builds the WASM plugin fixtures used by the C tests.

The fixtures implement Folio's core WASM ABI by hand (no WASI, no
toolchain): a fixed response buffer, and a second module whose handler
loops forever so the gas limit can be tested.
"""

import os
import struct

MAGIC = b"\0asm\x01\0\0\0"


def uleb(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def sleb(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if (value == 0 and not byte & 0x40) or (value == -1 and byte & 0x40):
            out.append(byte)
            return bytes(out)
        out.append(byte | 0x80)


def vec(items):
    return uleb(len(items)) + b"".join(items)


def name(text):
    raw = text.encode()
    return uleb(len(raw)) + raw


def section(section_id, payload):
    return bytes([section_id]) + uleb(len(payload)) + payload


def build(handler_body, response):
    # Types: 0 = () -> i32, 1 = (i32, i32) -> i32, 2 = (i32) -> i32
    types = [
        b"\x60" + vec([]) + vec([b"\x7f"]),
        b"\x60" + vec([b"\x7f", b"\x7f"]) + vec([b"\x7f"]),
        b"\x60" + vec([b"\x7f"]) + vec([b"\x7f"]),
    ]
    type_section = section(1, vec(types))
    functions = [0, 2, 1, 0, 0]
    function_section = section(3, vec([uleb(t) for t in functions]))
    memory_section = section(5, vec([b"\x00" + uleb(1)]))
    exports = [
        name("folio_api_version") + b"\x00" + uleb(0),
        name("folio_alloc") + b"\x00" + uleb(1),
        name("folio_handle") + b"\x00" + uleb(2),
        name("folio_result_ptr") + b"\x00" + uleb(3),
        name("folio_result_len") + b"\x00" + uleb(4),
        name("memory") + b"\x02" + uleb(0),
    ]
    export_section = section(7, vec(exports))
    bodies = [
        b"\x00" + b"\x41\x01\x0b",                    # api_version: 1
        b"\x00" + b"\x41" + sleb(1024) + b"\x0b",          # alloc: 1024
        b"\x00" + handler_body,                       # handle
        b"\x00" + b"\x41" + sleb(2048) + b"\x0b",          # result_ptr: 2048
        b"\x00" + b"\x41" + sleb(len(response)) + b"\x0b",  # result_len
    ]
    code_section = section(10, vec([uleb(len(b)) + b for b in bodies]))
    data = response.encode()
    data_section = section(11, vec([b"\x00" + b"\x41" + sleb(2048) + b"\x0b" + uleb(len(data)) + data]))
    return (MAGIC + type_section + function_section + memory_section +
            export_section + code_section + data_section)


def main():
    root = os.path.join(os.path.dirname(__file__), "..", "..",
                        "tests", "fixtures", "wasm-plugin")
    os.makedirs(root, exist_ok=True)
    response = '{"state":{"count":1},"ui":{"type":"label","text":"hola desde wasm"}}'
    # handle: return len(response)
    handler = b"\x41" + sleb(len(response)) + b"\x0b"
    with open(os.path.join(root, "plugin.wasm"), "wb") as file:
        file.write(build(handler, response))
    # A handler that never returns: loop { br 0 }
    loop = b"\x03\x40\x0c\x00\x0b\x41\x00\x0b"
    with open(os.path.join(root, "loop.wasm"), "wb") as file:
        file.write(build(loop, response))
    # Static widget tree for the hit-testing tests.
    widgets = (
        '{"state":{"count":0},"ui":{"type":"column","children":['
        '{"type":"button","id":"increment","label":"+"},'
        '{"type":"checkbox","id":"toggle","label":"hecho","checked":false},'
        '{"type":"slider","id":"level","min":0,"max":10,"value":5}]}}'
    )
    handler = b"\x41" + sleb(len(widgets)) + b"\x0b"
    with open(os.path.join(root, "widgets.wasm"), "wb") as file:
        file.write(build(handler, widgets))
    print("fixtures written in", os.path.abspath(root))


if __name__ == "__main__":
    main()
