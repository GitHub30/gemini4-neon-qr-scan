"""Generate Markdown summary and interactive HTML visual benchmark report from benchmarks/results.json."""

from __future__ import annotations

import json
from pathlib import Path


def main() -> None:
    repo_root = Path(__file__).resolve().parent.parent
    json_path = repo_root / "benchmarks" / "results.json"
    data = json.loads(json_path.read_text(encoding="utf-8"))

    simd = data["simd_backend"]
    cats = data["categories"]

    single_cats = [c for c in cats if not c["is_multiframe"]]
    mf_cats = [c for c in cats if c["is_multiframe"]]

    # Aggregate overall single-frame accuracy & speed per engine
    engine_names = [e["name"] for e in single_cats[0]["engines"]]
    totals = {n: {"dec": 0, "tot": 0, "false": 0, "ms": 0.0, "clean_ms": 0.0} for n in engine_names}
    for c in single_cats:
        for e in c["engines"]:
            st = totals[e["name"]]
            st["dec"] += e["decoded"]
            st["tot"] += e["total"]
            st["false"] += e["false_decodes"]
            st["ms"] += e["mean_ms"] * e["total"]
            if c["category"] == "01_Clean_VGA":
                st["clean_ms"] = e["median_ms"]

    md_lines = [
        f"# libneonqr Benchmark Report (`{simd}`)",
        "",
        "## Overall Single-Frame Summary (200 cases across 10 categories)",
        "",
        "| Engine | Overall Accuracy | Decoded / Total | False Decodes | Clean VGA Median (ms) | Clean VGA FPS | All-Category Mean (ms) |",
        "| :--- | :---: | :---: | :---: | :---: | :---: | :---: |",
    ]
    for n in engine_names:
        st = totals[n]
        acc = 100.0 * st["dec"] / max(1, st["tot"])
        mean_ms = st["ms"] / max(1, st["tot"])
        fps = 1000.0 / max(0.01, st["clean_ms"])
        md_lines.append(
            f"| **{n}** | **{acc:.1f}%** | {st['dec']}/{st['tot']} | {st['false']} | "
            f"{st['clean_ms']:.2f} ms | {fps:.0f} FPS | {mean_ms:.2f} ms |"
        )

    md_lines.extend([
        "",
        "## Per-Category Single-Frame Breakdown",
        "",
        "| Category | neonqr (Fast) | neonqr (Balanced) | neonqr (Robust) | ZXing-C++ (Fast) | ZXing-C++ (TryHarder) | ZBar 0.23 |",
        "| :--- | :---: | :---: | :---: | :---: | :---: | :---: |",
    ])
    for c in single_cats:
        emap = {e["name"]: e for e in c["engines"]}
        row = [f"**{c['category']}**"]
        for n in engine_names:
            e = emap[n]
            row.append(f"{e['accuracy_pct']:.0f}% ({e['median_ms']:.1f}ms)")
        md_lines.append("| " + " | ".join(row) + " |")

    if mf_cats:
        md_lines.extend([
            "",
            "## Multi-Frame Temporal Fusion vs Best-of-N Single-Frame",
            "",
            "| Category | neonqr (MultiFrame) | ZXing-C++ (Best-of-N) | ZBar (Best-of-N) |",
            "| :--- | :---: | :---: | :---: |",
        ])
        for c in mf_cats:
            emap = {e["name"]: e for e in c["engines"]}
            row = [f"**{c['category']}**"]
            for n in ["neonqr (MultiFrame)", "ZXing-C++ (Best-of-N)", "ZBar (Best-of-N)"]:
                e = emap[n]
                fr = f", {e['avg_frames']:.1f}f" if e["decoded"] > 0 else ""
                row.append(f"{e['accuracy_pct']:.0f}% ({e['mean_ms']:.1f}ms{fr})")
            md_lines.append("| " + " | ".join(row) + " |")

    out_md = repo_root / "benchmarks" / "BENCHMARK_REPORT.md"
    out_md.write_text("\n".join(md_lines) + "\n", encoding="utf-8")
    print(f"Wrote {out_md}")


if __name__ == "__main__":
    main()
