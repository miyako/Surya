#!/usr/bin/env python3
"""Freeze upstream Surya behaviour as golden vectors for the native tests.

  python generate.py /path/to/surya OUTPUT.jsonl [--random N]

The checkout must be datalab-to/surya at the revision recorded below. Needs
Pillow, numpy and beautifulsoup4. Only parser, geometry and pixel helpers are
loaded; no model and no network.
"""
import base64
import importlib.util
import json
import logging
import random
import subprocess
import sys
import types
from pathlib import Path

REVISION = "2b5782bf7b671eaf745283e76bb1b8524a52e1ea"


def load(root):
    for name in ("surya", "surya.inference", "surya.common"):
        package = types.ModuleType(name)
        package.__path__ = [str(root / name.replace(".", "/"))]
        sys.modules[name] = package
    log = types.ModuleType("surya.logging")
    log.get_logger = lambda: logging.getLogger("surya")
    sys.modules["surya.logging"] = log
    logging.disable(logging.CRITICAL)
    out = {}
    for name in ("surya.inference.compact", "surya.inference.merged_cells", "surya.inference.parsers",
                 "surya.inference.util", "surya.common.blank"):
        spec = importlib.util.spec_from_file_location(name, root / (name.replace(".", "/") + ".py"))
        module = importlib.util.module_from_spec(spec)
        sys.modules[name] = module
        spec.loader.exec_module(module)
        out[name.rsplit(".", 1)[1]] = module
    return out


CELLS = [
    "<|Table|><|0|><|0|><|1000|><|500|><table><tr><td>a<td>b<tr><td>c<td>d",
    "<|Section-Header|><|10|><|20|><|500|><|60|><h2>Intro</h2><|Text|><|10|><|70|><|900|><|300|><p>Body text",
    '<div data-bbox="10 20 500 80" data-label="Text"><p>hello</p></div>',
    '<div data-bbox="10,20,500,80" data-label="List-Group"><ul><li>a<li>b</ul></div>',
    "<|Text|><|10|><|20|>",
    "<|Text|><|10|><|20|><|500|><|60|><p>x</p><|Tab",
    "<|Text|><|10|><|20|><|500|><|60|><p>1 < 2 &amp; 3 > 2</p>",
    "<|Text|><|10|><|20|><|500|><|60|><p>日本語の本文です。</p><|Page-Footer|><|10|><|900|><|500|><|960|>３",
    "<|Equation-Block|><|1|><|2|><|3|><|4|><math display=\"block\">a < b \\times c</math>",
    "```html\n<|Text|><|1|><|2|><|300|><|40|><p>fenced</p>\n```",
    "", "   ", "plain text only", "<|", "<|Text|>", "<|Text|><|1|><|2|><|3|><|4|>",
    '<div data-label="Text"><p>no box</p></div>', '<div data-bbox="1 2 3" data-label="Text">x</div>',
    '<div data-bbox="1 2 3 4">no label</div>', '<div data-bbox="a b c d" data-label="Text">x</div>',
    '<div data-bbox="1 2 300 400" data-label="Table"><table><tr><td>a</td><td data-kind="right"></td></tr>'
    '<tr><td data-kind="down"></td><td data-kind="diag"></td></tr></table></div>',
    '<table><tr><th>h</th><th data-kind="right"></th><th>k</th></tr><tr><td>1</td><td>2</td><td>3</td></tr></table>',
    '<table><tr><td data-kind="right"></td><td>x</td></tr></table>',
    '<table><tbody><tr><td>a</td></tr><tr><td data-kind="down"></td></tr><tr><td data-kind="down"></td></tr></tbody></table>',
]
PIECES = ["<|Text|>", "<|Table|>", "<|Section-Header|>", "<|Picture|>", "<|10|>", "<|20|>", "<|500|>", "<|999|>", "<|1000|>",
          "<|0|><|0|><|900|><|500|>", "<|5|><|600|><|700|><|800|>", "<table>", "</table>", "<tr>", "</tr>", "<td>", "</td>", "<th>", "</th>",
          "<|td|>", "<|tr|>", "<td colspan=\"2\">", "<td rowspan='3'>", '<td data-kind="right">', '<td data-kind="down">', '<td data-kind="diag">',
          "<p>", "</p>", "<b>bold</b>", "<br>", "<br/>", "text ", "a &amp; b", " 1 < 2 ", "数式", "é", "\n", "  ", "<math>x^2</math>", "<math>",
          "</math>", "<div>", "</div>", '<div data-label="Text" data-bbox="1 2 30 40">', "<ul><li>", "</li>", "</ul>", "<img alt=\"a > b\"/>",
          "<|", "|>", "<", ">", "&", "&lt;", "&nbsp;", "<pre>", "</pre>", "<h2>", "</h2>", "<thead>", "</thead>", "<tbody>", "</tbody>"]
LAYOUTS = ['[{"label":"Text","bbox":"1 2 30 40","count":12}]', '[{"label":"Table","bbox":[1,2,3.5,4],"count":"7"}]', "```json\n[]\n```", "nothing",
           '[{"bbox":"1 2 3 4"}]', '[{"label":"Text","bbox":"1 2 3"},{"label":"Text","bbox":"5 6 7 8"}]', '[{"label":"Text","bbox":"1 2 3 4"', '{"a":1}',
           'Here: [{"label":"Text","bbox":"1, 2, 3, 4","count":null}] done', "[1,2]"]


def attempt(call):
    try:
        return call()
    except Exception:
        return {"raises": True}


def text_case(m, text):
    p = m["parsers"]
    page = attempt(lambda: [{"label": b.label, "bbox": list(b.bbox), "html": b.html, "truncated": b.truncated} for b in p.parse_full_page_html(text)])
    return {"kind": "text", "text": text, "compact": m["compact"].decode(text), "merged": attempt(lambda: m["merged_cells"].convert_merged_cells(text)),
            "page": page, "block": attempt(lambda: p.clean_block_html(text))}


def main():
    root, target = Path(sys.argv[1]), Path(sys.argv[2])
    count = int(sys.argv[4]) if len(sys.argv) > 3 else 60
    head = subprocess.check_output(["git", "-C", str(root), "rev-parse", "HEAD"], text=True).strip()
    if head != REVISION:
        raise SystemExit(f"expected upstream {REVISION}, found {head}")
    m = load(root)
    from PIL import Image
    rng = random.Random(20261222)
    sample = (root / "tests/assets/compact_full_page_sample.txt").read_text()
    cases = [text_case(m, t) for t in CELLS + [sample]]
    for _ in range(count):
        if rng.random() < 0.3:
            base = rng.choice(CELLS + [sample])
            text = base[: rng.randrange(len(base) + 1)] + "".join(rng.choices(PIECES, k=rng.randrange(4)))
        else:
            text = "".join(rng.choices(PIECES, k=rng.randrange(1, 28)))
        cases.append(text_case(m, text))
    for text in LAYOUTS:
        cases.append({"kind": "layout", "text": text, "blocks": attempt(
            lambda: [{"label": b.label, "bbox": list(b.bbox), "count": b.count} for b in m["parsers"].parse_layout(text)])})
    for _ in range(max(20, count // 4)):
        unit = "".join(rng.choices("abc <p>日本.", k=rng.randrange(1, 40)))
        text = "".join(rng.choices("xyz ", k=rng.randrange(40))) + unit * rng.randrange(1, 20) + rng.choice(["", unit[: len(unit) // 2], "tail"])
        cases.append({"kind": "repeat", "text": text, "whole": m["util"].detect_repeat_token(text), "cut": m["util"].detect_repeat_token(text, cut_from_end=50)})
    for _ in range(max(12, count // 40)):
        w, h = rng.choice([(rng.randrange(1, 90), rng.randrange(1, 90)), (rng.randrange(200, 420), rng.randrange(20, 300))])
        seed = rng.randrange(1 << 30)
        noise, x = bytearray(), seed
        for _ in range(w * h * 3):
            x = (x * 1103515245 + 12345) & 0x7FFFFFFF
            noise.append(x >> 16 & 255)
        image = Image.frombytes("RGB", (w, h), bytes(noise))
        fitted = m["util"].scale_to_fit(image)
        data = fitted.tobytes()
        total = 0
        for i in range(0, len(data)):
            total = (total * 31 + data[i]) & 0xFFFFFFFF
        cases.append({"kind": "resize", "seed": seed, "size": [w, h], "fitted": list(fitted.size), "hash": total, "head": base64.b64encode(data[:48]).decode()})
    for w, h in [(1, 1), (1654, 2339), (3072, 2048), (2048, 3072), (10000, 10000), (10000, 1), (1, 10000), (9000, 300), (4961, 7016), (50176, 1), (1792, 28), (100, 5000), (2550, 3300)]:
        class Fake:
            size = (w, h)
            def resize(self, size, *a, **k): return types.SimpleNamespace(size=size)
        cases.append({"kind": "size", "size": [w, h], "fitted": list(m["util"].scale_to_fit(Fake()).size)})
    for color, dots in [((255, 255, 255), 0), ((250, 250, 250), 3), ((10, 20, 30), 0), ((255, 255, 255), 400), ((200, 200, 200), 2)]:
        image = Image.new("RGB", (100, 80), color)
        for i in range(dots): image.putpixel((i * 7 % 100, i * 3 % 80), (0, 0, 0))
        cases.append({"kind": "blank", "color": list(color), "dots": dots, "blank": bool(m["blank"].is_blank_region(image))})
    with target.open("w", encoding="utf-8", newline="\n") as out:
        for case in cases:
            out.write(json.dumps(case, ensure_ascii=False, separators=(",", ":")) + "\n")
    print(len(cases), "cases")


if __name__ == "__main__":
    main()
