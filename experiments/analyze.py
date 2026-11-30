#!/usr/bin/env python3
"""Summarizes the experiment results. Reads only the raw data and recomputes every number.

Inputs (all produced by the scripts in experiments/):
  results/raw.csv     one row per (config, instance): answer, wall time, peak memory, certificate sizes
  results/certs.csv   one row per certificate: Carcara result, check time, check memory
  results/raw/C/<instance>/certs/session_*.manifest.json
                      per certificate: number of states of both operands and of the product
  results/env.txt     environment of the run (copied into the summary header)

Outputs, in results/analysis/:
  summary.txt             all numbers, in plain text, with their definitions
  tables.tex              LaTeX tables for the report
  per_instance.csv        one row per instance with the three configs side by side
  cert_size_vs_states.csv one row per certificate: parent state counts and file sizes (plot data)
  time_ratio.csv          per-instance time ratios B/A and C/A (plot data)

Figures (PDF for the report, PNG for quick viewing) are drawn with matplotlib:
  cert_size_vs_states   certificate size against |A| x |B|, log-log, with a linear reference line
  time_scatter          per-instance time of B and of C against A, log-log
  time_ratio_ecdf       cumulative distribution of the per-instance ratios B/A and C/A
  carcara_time_vs_size  Carcara check time against certificate size, log-log
The tables and the plot-data CSVs only need the standard library. Without matplotlib the
figures are skipped (use --no-figures to skip them on purpose).

Usage: experiments/analyze.py [--results DIR] [--no-figures]
"""

import argparse
import csv
import json
import math
import statistics
import sys
from pathlib import Path


# ---------------------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------------------

def percentile(values, p):
    """Linear-interpolation percentile (p in 0..100) of a non-empty list."""
    s = sorted(values)
    if len(s) == 1:
        return s[0]
    k = (len(s) - 1) * p / 100.0
    lo, hi = math.floor(k), math.ceil(k)
    return s[lo] + (s[hi] - s[lo]) * (k - lo)


def geomean(values):
    return math.exp(sum(math.log(v) for v in values) / len(values))


def tex(s):
    """Escape the characters LaTeX treats specially in plain text."""
    return str(s).replace("\\", "\\textbackslash{}").replace("_", "\\_").replace("%", "\\%").replace("&", "\\&")


def fmt(x, digits=3):
    if isinstance(x, float):
        return f"{x:.{digits}f}"
    return str(x)


def human_bytes(n):
    for unit in ("B", "KB", "MB", "GB"):
        if abs(n) < 1000 or unit == "GB":
            return f"{n:.0f} {unit}" if unit == "B" else f"{n:.1f} {unit}"
        n /= 1000.0


# ---------------------------------------------------------------------------------------
# Loading
# ---------------------------------------------------------------------------------------

def load_raw(path):
    """Returns {config: {instance: row}}. Warns about duplicate rows (keeps the last)."""
    data = {"A": {}, "B": {}, "C": {}}
    duplicates = 0
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            cfg, inst = row["config"], row["instance"]
            if inst in data[cfg]:
                duplicates += 1
            data[cfg][inst] = row
    return data, duplicates


def load_certs(path):
    if not path.exists():
        return []
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def load_manifests(raw_c_dir):
    """Returns {(instance, cert): (states_a, states_b, states_product)} from the session manifests."""
    out = {}
    for manifest in raw_c_dir.glob("*/certs/session_*.manifest.json"):
        instance = manifest.parent.parent.name
        try:
            doc = json.loads(manifest.read_text())
        except (OSError, json.JSONDecodeError):
            continue
        for c in doc.get("certificates", []):
            out[(instance, c["file"])] = (
                c["operand_a"]["states"], c["operand_b"]["states"], c["product"]["states"])
    return out


# ---------------------------------------------------------------------------------------
# Main analysis
# ---------------------------------------------------------------------------------------

def make_figures(out_dir, pts, ratio_rows, certs):
    """Draws the figures with matplotlib. Raises ImportError if matplotlib is missing.

    pts          (instance, cert, states_a, states_b, states_product, smt_bytes, alethe_bytes)
    ratio_rows   (instance, wall_A, wall_B, wall_C, B/A, C/A)
    certs        rows of certs.csv
    """
    import matplotlib
    matplotlib.use("Agg")                      # no display needed
    import matplotlib.pyplot as plt

    plt.rcParams.update({
        "font.size": 8, "axes.labelsize": 8, "legend.fontsize": 7,
        "xtick.labelsize": 7, "ytick.labelsize": 7,
        "pdf.fonttype": 42, "ps.fonttype": 42,  # embed TrueType fonts (accepted by publishers)
        "axes.grid": True, "grid.alpha": 0.25,
    })

    def save(fig, name):
        fig.tight_layout()
        fig.savefig(out_dir / f"{name}.pdf")
        fig.savefig(out_dir / f"{name}.png", dpi=200)
        plt.close(fig)

    # 1. Certificate size against the number of parent state pairs.
    if pts:
        xs = [p[2] * p[3] for p in pts]
        ys = [p[5] + p[6] for p in pts]
        per_pair = statistics.median(y / x for x, y in zip(xs, ys) if x > 0)
        fig, ax = plt.subplots(figsize=(3.4, 2.7))
        ax.scatter(xs, ys, s=5, alpha=0.5, linewidths=0, label="certificates")
        lo, hi = min(xs), max(xs)
        ax.plot([lo, hi], [per_pair * lo, per_pair * hi], "r--", linewidth=1,
                label=f"{per_pair:.0f} bytes per pair")
        ax.set_xscale("log"); ax.set_yscale("log")
        ax.set_xlabel("$|A| \\times |B|$ (parent state pairs)")
        ax.set_ylabel("certificate size (bytes)")
        ax.legend(loc="upper left")
        save(fig, "cert_size_vs_states")

    # 2. Per-instance time: B and C against A.
    if ratio_rows:
        a = [r[1] for r in ratio_rows]
        lim_lo = min(min(a), min(r[2] for r in ratio_rows), min(r[3] for r in ratio_rows)) * 0.8
        lim_hi = max(max(a), max(r[2] for r in ratio_rows), max(r[3] for r in ratio_rows)) * 1.25
        fig, axes = plt.subplots(1, 2, figsize=(6.6, 3.1), sharex=True, sharey=True)
        for ax, idx, name in ((axes[0], 2, "B (patched, hook off)"), (axes[1], 3, "C (patched, hook on)")):
            ax.scatter(a, [r[idx] for r in ratio_rows], s=4, alpha=0.3, linewidths=0)
            ax.plot([lim_lo, lim_hi], [lim_lo, lim_hi], "r--", linewidth=1, label="equal time")
            ax.set_xscale("log"); ax.set_yscale("log")
            ax.set_xlim(lim_lo, lim_hi); ax.set_ylim(lim_lo, lim_hi)
            ax.set_xlabel("A: unpatched solver, time (s)")
            ax.set_ylabel(f"{name}, time (s)")
            ax.legend(loc="upper left")
        save(fig, "time_scatter")

        # 3. Distribution of the per-instance time ratios.
        fig, ax = plt.subplots(figsize=(3.4, 2.7))
        for idx, name in ((4, "B / A"), (5, "C / A")):
            vals = sorted(r[idx] for r in ratio_rows)
            ax.step(vals, [(k + 1) / len(vals) for k in range(len(vals))], where="post", label=name)
        ax.axvline(1.0, color="gray", linewidth=0.8)
        ax.set_xscale("log")
        ax.set_xlabel("per-instance time ratio")
        ax.set_ylabel("fraction of instances")
        ax.legend(loc="lower right")
        save(fig, "time_ratio_ecdf")

    # 4. Carcara checking time against certificate size.
    if certs:
        sz = [int(r["smt_bytes"]) + int(r["alethe_bytes"]) for r in certs]
        ct = [max(float(r["check_s"]), 1e-4) for r in certs]
        fig, ax = plt.subplots(figsize=(3.4, 2.7))
        ax.scatter(sz, ct, s=5, alpha=0.4, linewidths=0)
        ax.set_xscale("log"); ax.set_yscale("log")
        ax.set_xlabel("certificate size (bytes)")
        ax.set_ylabel("Carcara check time (s)")
        save(fig, "carcara_time_vs_size")


def main():
    ap = argparse.ArgumentParser(description="Summarize NoodleProof experiment results.")
    ap.add_argument("--results", default=str(Path(__file__).resolve().parent.parent / "results"))
    ap.add_argument("--no-figures", action="store_true", help="do not draw the matplotlib figures")
    args = ap.parse_args()

    results = Path(args.results)
    out_dir = results / "analysis"
    out_dir.mkdir(parents=True, exist_ok=True)

    raw, duplicates = load_raw(results / "raw.csv")
    certs = load_certs(results / "certs.csv")
    manifests = load_manifests(results / "raw" / "C")

    lines = []          # summary.txt
    tex_tables = []     # tables.tex

    def say(s=""):
        lines.append(s)

    say("NoodleProof experiment summary")
    say("=" * 30)
    # The environment report: results/env.txt, or one results/env_<config>.txt per configuration.
    env_files = [results / "env.txt"] if (results / "env.txt").exists() else \
        [results / f"env_{c}.txt" for c in "ABC" if (results / f"env_{c}.txt").exists()]
    for env in env_files:
        say(f"Environment ({env.relative_to(results.parent)}):")
        for l in env.read_text().splitlines():
            say("  " + l)
        say()
    if duplicates:
        say(f"WARNING: {duplicates} duplicate rows in raw.csv (the last row per config and instance is used).")
        say()

    all_instances = sorted(set(raw["A"]) | set(raw["B"]) | set(raw["C"]))
    n_total = len(all_instances)

    # ---- 1. Outcomes per configuration --------------------------------------------------
    answers = ["unsat", "sat", "unknown", "timeout", "oom", "error"]
    say("1. Outcomes per configuration (instances)")
    say("   A = unpatched solver, B = patched, hook off, C = patched, hook on (certificates written)")
    header = f"   {'config':<8}" + "".join(f"{a:>9}" for a in answers) + f"{'total':>9}"
    say(header)
    outcome_rows = []
    for cfg in "ABC":
        counts = {a: sum(1 for r in raw[cfg].values() if r["answer"] == a) for a in answers}
        total = len(raw[cfg])
        say(f"   {cfg:<8}" + "".join(f"{counts[a]:>9}" for a in answers) + f"{total:>9}")
        outcome_rows.append((cfg, counts, total))
    say()

    tex_tables.append(
        "% Table: outcomes per configuration\n"
        "\\begin{tabular}{lrrrrrr}\n\\hline\n"
        "Config & unsat & sat & unknown & timeout & oom & error \\\\\n\\hline\n"
        + "".join(f"{cfg} & " + " & ".join(str(c[a]) for a in answers) + " \\\\\n" for cfg, c, _ in outcome_rows)
        + "\\hline\n\\end{tabular}\n")

    # ---- 2. Agreement ------------------------------------------------------------------
    definitive = {"sat", "unsat", "unknown"}
    common_def = [i for i in all_instances
                  if all(i in raw[c] and raw[c][i]["answer"] in definitive for c in "ABC")]
    disagree = [i for i in common_def if len({raw[c][i]["answer"] for c in "ABC"}) > 1]
    not_all_def = [i for i in all_instances if i not in set(common_def)]
    say("2. Answer agreement")
    say(f"   Instances where all three configs gave a definitive answer: {len(common_def)} of {n_total}")
    say(f"   Disagreements among those: {len(disagree)}")
    for i in disagree[:20]:
        say(f"     {i}: " + ", ".join(f"{c}={raw[c][i]['answer']}" for c in "ABC"))
    say(f"   Instances where at least one config did not finish: {len(not_all_def)}")
    for i in not_all_def:
        say(f"     {i}: " + ", ".join(
            f"{c}={raw[c][i]['answer']}({float(raw[c][i]['wall_s']):.1f}s,{int(raw[c][i]['max_rss_kb'])/1024:.0f}MB)"
            if i in raw[c] else f"{c}=missing" for c in "ABC"))
    say()

    # ---- 3. Coverage and soundness (certificates) ---------------------------------------
    a_unsat = [i for i in all_instances if i in raw["A"] and raw["A"][i]["answer"] == "unsat"]
    c_unsat = [i for i in a_unsat if i in raw["C"] and raw["C"][i]["answer"] == "unsat"]
    with_cert = [i for i in c_unsat if int(raw["C"][i]["n_certs"]) > 0]
    without_cert = [i for i in c_unsat if int(raw["C"][i]["n_certs"]) == 0]
    c_lost = [i for i in a_unsat if i not in set(c_unsat)]

    cert_by_instance = {}
    for r in certs:
        cert_by_instance.setdefault(r["instance"], []).append(r)
    result_counts = {}
    for r in certs:
        result_counts[r["result"]] = result_counts.get(r["result"], 0) + 1
    n_certs_written = sum(int(r["n_certs"]) for r in raw["C"].values())
    n_checked = len(certs)
    n_valid = result_counts.get("valid", 0)
    inst_all_valid = [i for i in with_cert
                      if i in cert_by_instance
                      and len(cert_by_instance[i]) == int(raw["C"][i]["n_certs"])
                      and all(r["result"] == "valid" for r in cert_by_instance[i])]

    say("3. Certificate coverage and validation (Carcara)")
    say(f"   Instances config A answered unsat: {len(a_unsat)}")
    say(f"   ... of which C also answered unsat: {len(c_unsat)} (C did not finish on {len(c_lost)})")
    say(f"   Instances with at least one certificate: {len(with_cert)}"
        f" ({100.0 * len(with_cert) / max(1, len(c_unsat)):.1f}% of C's unsat)")
    say(f"   Instances with no certificate: {len(without_cert)}"
        f" ({100.0 * len(without_cert) / max(1, len(c_unsat)):.1f}%)")
    say(f"   Certificates written: {n_certs_written}; checked by Carcara: {n_checked}")
    if n_checked != n_certs_written:
        say("   WARNING: not every written certificate has been checked (run experiments/check_certs.sh).")
    say("   Carcara results: " + ", ".join(f"{k}={v}" for k, v in sorted(result_counts.items())))
    say(f"   Valid certificates / certificates checked: {n_valid} / {n_checked}"
        f" = {100.0 * n_valid / max(1, n_checked):.2f}%")
    say(f"   Instances whose certificates are all valid / A's unsat instances: {len(inst_all_valid)} / {len(a_unsat)}"
        f" = {100.0 * len(inst_all_valid) / max(1, len(a_unsat)):.2f}%")
    say("   Note: an instance with no certificate is not a failed certificate. See 'Instances with no certificate'.")
    say()

    # ---- 4. Time and memory overhead ----------------------------------------------------
    say("4. Time and memory overhead")
    say("   Computed over instances that all three configs answered unsat (single run each).")
    common = [i for i in all_instances
              if all(i in raw[c] and raw[c][i]["answer"] == "unsat" for c in "ABC")]
    say(f"   Instances compared: {len(common)}")
    wall = {c: [float(raw[c][i]["wall_s"]) for i in common] for c in "ABC"}
    rss = {c: [int(raw[c][i]["max_rss_kb"]) / 1024.0 for i in common] for c in "ABC"}
    tot = {c: sum(wall[c]) for c in "ABC"}
    say("   Wall time (s):  config   total     median    mean      p90       p99       max")
    for c in "ABC":
        w = wall[c]
        say(f"                   {c:<6} {tot[c]:>8.1f} {statistics.median(w):>9.4f} {statistics.mean(w):>9.4f} "
            f"{percentile(w, 90):>9.4f} {percentile(w, 99):>9.4f} {max(w):>9.3f}")
    say(f"   Ratio of totals:  B/A = {tot['B'] / tot['A']:.3f}   C/A = {tot['C'] / tot['A']:.3f}   C/B = {tot['C'] / tot['B']:.3f}")

    ratio_rows = []
    for k, i in enumerate(common):
        a, b, c = wall["A"][k], wall["B"][k], wall["C"][k]
        ratio_rows.append((i, a, b, c, b / a, c / a))
    rb = [r[4] for r in ratio_rows]
    rc = [r[5] for r in ratio_rows]
    say(f"   Per-instance ratio B/A: median {statistics.median(rb):.3f}, geometric mean {geomean(rb):.3f}, "
        f"p90 {percentile(rb, 90):.3f}, p99 {percentile(rb, 99):.3f}")
    say(f"   Per-instance ratio C/A: median {statistics.median(rc):.3f}, geometric mean {geomean(rc):.3f}, "
        f"p90 {percentile(rc, 90):.3f}, p99 {percentile(rc, 99):.3f}")
    cert_set = set(with_cert)
    rc_cert = [r[5] for r in ratio_rows if r[0] in cert_set]
    rc_nocert = [r[5] for r in ratio_rows if r[0] not in cert_set]
    if rc_cert:
        say(f"   C/A on instances with a certificate ({len(rc_cert)}): median {statistics.median(rc_cert):.3f}, "
            f"geometric mean {geomean(rc_cert):.3f}")
    if rc_nocert:
        say(f"   C/A on instances without a certificate ({len(rc_nocert)}): median {statistics.median(rc_nocert):.3f}, "
            f"geometric mean {geomean(rc_nocert):.3f}")
    say("   CAUTION: most instances run in 10-100 ms, so process start-up dominates and ratios are noisy.")
    say("   B and A run the same algorithm, so B/A estimates the measurement noise, not a real cost.")
    say("   Peak memory (MB):  config   median    p99       max")
    for c in "ABC":
        m = rss[c]
        say(f"                      {c:<6} {statistics.median(m):>8.1f} {percentile(m, 99):>8.1f} {max(m):>9.1f}")
    # Instances that did not finish in some config, with their memory use.
    say()

    tex_tables.append(
        "% Table: time and memory over instances solved by all configs\n"
        "\\begin{tabular}{lrrrrr}\n\\hline\n"
        "Config & Total time (s) & Median time (ms) & p99 time (ms) & Median mem (MB) & Max mem (MB) \\\\\n\\hline\n"
        + "".join(
            f"{c} & {tot[c]:.1f} & {1000 * statistics.median(wall[c]):.1f} & {1000 * percentile(wall[c], 99):.1f} & "
            f"{statistics.median(rss[c]):.1f} & {max(rss[c]):.1f} \\\\\n" for c in "ABC")
        + "\\hline\n\\end{tabular}\n")

    # ---- 5. Certificate sizes -----------------------------------------------------------
    say("5. Certificate sizes and Carcara checking cost")
    sizes = [int(r["smt_bytes"]) + int(r["alethe_bytes"]) for r in certs]
    if sizes:
        say(f"   Per certificate (.smt2 + .alethe), bytes: min {min(sizes)}, median {statistics.median(sizes):.0f}, "
            f"p90 {percentile(sizes, 90):.0f}, p99 {percentile(sizes, 99):.0f}, max {max(sizes)}")
        say(f"   Total size of all certificates: {human_bytes(sum(sizes))}")
        say(f"   .alethe share of the total: {100.0 * sum(int(r['alethe_bytes']) for r in certs) / sum(sizes):.1f}%")
        ct = [float(r["check_s"]) for r in certs]
        cm = [int(r["max_rss_kb"]) / 1024.0 for r in certs]
        say(f"   Carcara check time (s): total {sum(ct):.1f}, median {statistics.median(ct):.4f}, "
            f"p99 {percentile(ct, 99):.3f}, max {max(ct):.3f}")
        say(f"   Carcara peak memory (MB): median {statistics.median(cm):.1f}, max {max(cm):.1f}")
        bad = [r for r in certs if r["result"] != "valid"]
        say(f"   Certificates not valid: {len(bad)}")
        for r in bad[:20]:
            say(f"     {r['instance']}/{r['cert']}: {r['result']}")
        biggest = sorted(certs, key=lambda r: -(int(r["smt_bytes"]) + int(r["alethe_bytes"])))[:5]
        say("   Largest certificates:")
        for r in biggest:
            say(f"     {r['instance']}/{r['cert']}: {human_bytes(int(r['smt_bytes']) + int(r['alethe_bytes']))}"
                f", Carcara {float(r['check_s']):.2f} s ({r['result']})")
    else:
        say("   No certificates were checked yet (results/certs.csv is missing or empty).")
    say()

    # ---- 6. Certificate size against operand sizes ---------------------------------------
    say("6. Certificate size against the operand state counts")
    pts = []
    for r in certs:
        key = (r["instance"], r["cert"])
        if key in manifests:
            sa, sb, sp = manifests[key]
            pts.append((r["instance"], r["cert"], sa, sb, sp,
                        int(r["smt_bytes"]), int(r["alethe_bytes"])))
    if len(pts) >= 3:
        xs = [math.log(p[2] * p[3]) for p in pts if p[2] * p[3] > 0]
        ys = [math.log(p[5] + p[6]) for p in pts if p[2] * p[3] > 0]
        r_pair = statistics.correlation(xs, ys)
        prod_x = [math.log(p[4]) for p in pts if p[4] > 0]
        prod_y = [math.log(p[5] + p[6]) for p in pts if p[4] > 0]
        r_prod = statistics.correlation(prod_x, prod_y) if len(prod_x) >= 3 else float("nan")
        bytes_per_pair = [(p[5] + p[6]) / (p[2] * p[3]) for p in pts if p[2] * p[3] > 0]
        say(f"   Certificates with a manifest entry: {len(pts)}")
        say(f"   Correlation of log(size) with log(|A| x |B|): {r_pair:.3f}")
        say(f"   Correlation of log(size) with log(|product|):  {r_prod:.3f}")
        say(f"   Bytes per parent state pair (|A| x |B|): median {statistics.median(bytes_per_pair):.0f}, "
            f"p90 {percentile(bytes_per_pair, 90):.0f}")
        say(f"   |A| x |B| : min {min(p[2] * p[3] for p in pts)}, median "
            f"{statistics.median(p[2] * p[3] for p in pts):.0f}, max {max(p[2] * p[3] for p in pts)}")
        say(f"   |product|: min {min(p[4] for p in pts)}, median {statistics.median(p[4] for p in pts):.0f}, "
            f"max {max(p[4] for p in pts)}")
    else:
        say("   Not enough manifest data.")
    say()

    # ---- Outputs ------------------------------------------------------------------------
    (out_dir / "summary.txt").write_text("\n".join(lines) + "\n")

    if sizes:
        tex_tables.append(
            "% Table: certificates\n"
            "\\begin{tabular}{lr}\n\\hline\n"
            f"Instances answered unsat by A & {len(a_unsat)} \\\\\n"
            f"Instances with a certificate (C) & {len(with_cert)} \\\\\n"
            f"Instances without a certificate (C) & {len(without_cert)} \\\\\n"
            f"Certificates checked & {n_checked} \\\\\n"
            f"Certificates valid (Carcara) & {n_valid} \\\\\n"
            f"Median certificate size & {tex(human_bytes(statistics.median(sizes)))} \\\\\n"
            f"Largest certificate & {tex(human_bytes(max(sizes)))} \\\\\n"
            f"Total certificate size & {tex(human_bytes(sum(sizes)))} \\\\\n"
            "\\hline\n\\end{tabular}\n")
    (out_dir / "tables.tex").write_text("\n".join(tex_tables))

    with open(out_dir / "per_instance.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["instance", "answer_A", "answer_B", "answer_C", "wall_A", "wall_B", "wall_C",
                    "rss_kb_A", "rss_kb_B", "rss_kb_C", "n_certs", "smt_bytes", "alethe_bytes"])
        for i in all_instances:
            row = [i]
            row += [raw[c][i]["answer"] if i in raw[c] else "" for c in "ABC"]
            row += [raw[c][i]["wall_s"] if i in raw[c] else "" for c in "ABC"]
            row += [raw[c][i]["max_rss_kb"] if i in raw[c] else "" for c in "ABC"]
            ci = raw["C"].get(i)
            row += [ci["n_certs"], ci["smt_bytes"], ci["alethe_bytes"]] if ci else ["", "", ""]
            w.writerow(row)

    with open(out_dir / "cert_size_vs_states.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["instance", "cert", "states_a", "states_b", "states_product", "smt_bytes", "alethe_bytes"])
        w.writerows(pts)

    with open(out_dir / "time_ratio.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["instance", "wall_A", "wall_B", "wall_C", "ratio_B_over_A", "ratio_C_over_A"])
        w.writerows(ratio_rows)

    # Figures.
    if args.no_figures:
        say_figs = "Figures skipped (--no-figures)."
    else:
        try:
            make_figures(out_dir, pts, ratio_rows, certs)
            say_figs = "Figures written: " + ", ".join(
                sorted(p.name for p in out_dir.glob("*.pdf")))
        except ImportError:
            say_figs = "matplotlib is not installed: figures skipped (the plot-data CSVs were written)."

    print("\n".join(lines))
    print(say_figs)
    print(f"Wrote files to {out_dir}")


if __name__ == "__main__":
    sys.exit(main())
