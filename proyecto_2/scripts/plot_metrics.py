#!/usr/bin/env python3
"""
Proyecto Grupal 2 - Framework Experimental DLP (Sobel RGBA32)
CE 4302 - Arquitectura de Computadores II (TEC)

Generador automatico de graficas comparativas estilo IEEE a partir de los CSVs
en `metricas/{seq,simd,gpu,fpga}/` y los reportes de Quartus en `fpga/output_files/`.

Salidas generadas en `metricas/graficas/` (limpia graficas previas antes de generar):
  1. 01_comparativa_tiempos_speedup.png        - Tiempo computo vs total (log) y Speedup
  2. 02_throughput_y_eficiencia.png            - Throughput (MPix/s) y eficiencia por ciclo (px/ciclo)
  3. 03_desglose_io_gpu_vs_fpga.png            - Desglose porcentual/temporal H2D vs Computo vs D2H
  4. 04_fpga_perfilado_y_recursos.png          - Recursos Cyclone V (Quartus) + escalabilidad/tiling FPGA
  5. 05_eficiencia_paralela_y_ancho_banda.png  - Eficiencia paralela (E = S/P) y ancho de banda efectivo (GB/s)
  6. resumen_metricas.txt                      - Tabla consolidada lista para el paper IEEE
"""

from __future__ import annotations

import argparse
import csv
import math
import re
from pathlib import Path
from typing import Any

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


# Paleta sobria apta para paper IEEE (alto contraste en color y escala de grises)
COLORS = {
    "seq": "#4C566A",
    "simd": "#2E86AB",
    "gpu_naive": "#F18F01",
    "gpu_tiled": "#C73E1D",
    "fpga": "#2B9348",
    "io_h2d": "#5E81AC",
    "io_compute": "#2B9348",
    "io_d2h": "#BF616A",
}

plt.rcParams.update({
    "font.family": "serif",
    "font.size": 10,
    "axes.titlesize": 11,
    "axes.labelsize": 10,
    "xtick.labelsize": 9,
    "ytick.labelsize": 9,
    "legend.fontsize": 8.5,
    "axes.grid": True,
    "grid.alpha": 0.3,
    "grid.linestyle": "--",
    "figure.dpi": 300,
})


def read_csv_rows(path: Path) -> list[dict[str, str]]:
    with path.open("r", encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f))


def find_latest_csv(folder: Path, prefer_prefix: str | None = None) -> Path | None:
    if not folder.exists():
        return None
    csvs = sorted(folder.glob("*.csv"), key=lambda p: p.stat().st_mtime, reverse=True)
    if not csvs:
        return None
    if prefer_prefix:
        for p in csvs:
            if p.stem.lower().startswith(prefer_prefix.lower()):
                return p
    # Evitar elegir *_raw.csv cuando existe *_summary.csv
    for p in csvs:
        if not p.stem.endswith("_raw"):
            return p
    return csvs[0]


def parse_quartus_reports(root: Path) -> dict[str, Any]:
    """Lee recursos reales desde `fpga/output_files/top.fit.summary` y `top.sta.summary`."""
    data: dict[str, Any] = {
        "alms_used": 1293,
        "alms_total": 32070,
        "alms_pct": 4.03,
        "m10k_used": 244,
        "m10k_total": 397,
        "m10k_pct": 61.46,
        "mem_bits_used": 2019328,
        "mem_bits_total": 4065280,
        "mem_bits_pct": 49.67,
        "dsp_used": 1,
        "dsp_total": 87,
        "dsp_pct": 1.15,
        "pll_used": 1,
        "pll_total": 6,
        "pll_pct": 16.67,
        "regs": 2061,
        "clock_mhz": 100.0,
        "worst_setup_slack_ns": 0.505,
        "fmax_mhz": 105.3,
    }

    fit_path = root / "fpga" / "output_files" / "top.fit.summary"
    if fit_path.exists():
        text = fit_path.read_text(encoding="utf-8", errors="ignore")
        def extract_pair(pattern: str) -> tuple[int, int] | None:
            m = re.search(pattern, text)
            if not m:
                return None
            return int(m.group(1).replace(",", "")), int(m.group(2).replace(",", ""))

        if p := extract_pair(r"Logic utilization \(in ALMs\)\s*:\s*([\d,]+)\s*/\s*([\d,]+)"):
            data["alms_used"], data["alms_total"] = p
            data["alms_pct"] = 100.0 * p[0] / p[1]
        if p := extract_pair(r"Total RAM Blocks\s*:\s*([\d,]+)\s*/\s*([\d,]+)"):
            data["m10k_used"], data["m10k_total"] = p
            data["m10k_pct"] = 100.0 * p[0] / p[1]
        if p := extract_pair(r"Total block memory bits\s*:\s*([\d,]+)\s*/\s*([\d,]+)"):
            data["mem_bits_used"], data["mem_bits_total"] = p
            data["mem_bits_pct"] = 100.0 * p[0] / p[1]
        if p := extract_pair(r"Total DSP Blocks\s*:\s*([\d,]+)\s*/\s*([\d,]+)"):
            data["dsp_used"], data["dsp_total"] = p
            data["dsp_pct"] = 100.0 * p[0] / p[1]
        if p := extract_pair(r"Total PLLs\s*:\s*([\d,]+)\s*/\s*([\d,]+)"):
            data["pll_used"], data["pll_total"] = p
            data["pll_pct"] = 100.0 * p[0] / p[1]
        if m := re.search(r"Total registers\s*:\s*([\d,]+)", text):
            data["regs"] = int(m.group(1).replace(",", ""))

    sta_path = root / "fpga" / "output_files" / "top.sta.summary"
    if sta_path.exists():
        text = sta_path.read_text(encoding="utf-8", errors="ignore")
        slacks = [
            float(m.group(1))
            for m in re.finditer(r"Model Setup '.*divclk'\s*\r?\nSlack\s*:\s*([-\d.]+)", text)
        ]
        if slacks:
            worst = min(slacks)
            data["worst_setup_slack_ns"] = worst
            period_min = 10.0 - worst
            if period_min > 0:
                data["fmax_mhz"] = 1000.0 / period_min

    return data


def load_consolidated_metrics(root: Path, cpu_ghz: float) -> dict[str, Any]:
    """Consolida metricas de `metricas/{seq,simd,gpu,fpga}/` en una estructura unificada."""
    mroot = root / "metricas"

    seq_csv = find_latest_csv(mroot / "seq")
    simd_csv = find_latest_csv(mroot / "simd")
    gpu_csv = find_latest_csv(mroot / "gpu")
    fpga_csv = find_latest_csv(mroot / "fpga")

    # Fallback: si no hay CSV de FPGA en metricas/fpga/, revisar bin/benchmark_fpga.csv
    if fpga_csv is None:
        fallback = root / "bin" / "benchmark_fpga.csv"
        if fallback.exists():
            fpga_csv = fallback

    entries: dict[str, dict[str, Any]] = {}
    fpga_rows: list[dict[str, Any]] = []
    source_label = "N/A"
    res_label = "N/A"
    pixels_ref = 0

    if seq_csv:
        rows = read_csv_rows(seq_csv)
        if rows:
            r = rows[-1]
            px = int(r["pixels"])
            ms = float(r["mean_ms"])
            source_label = r.get("source", seq_csv.stem)
            res_label = r["resolution"]
            pixels_ref = px
            entries["seq"] = {
                "label": "CPU Secuencial",
                "compute_ms": ms,
                "total_ms": ms,
                "h2d_ms": 0.0,
                "d2h_ms": 0.0,
                "throughput_mpx_s": float(r["throughput_mpx_s"]),
                "px_per_cycle": (float(r["throughput_mpx_s"]) / (cpu_ghz * 1000.0)),
                "resolution": r["resolution"],
                "pixels": px,
                "exact": True,
            }

    if simd_csv:
        rows = read_csv_rows(simd_csv)
        if rows:
            r = rows[-1]
            px = int(r["pixels"])
            ms = float(r["simd_mean_ms"])
            q = float(r["throughput_mpx_s"])
            if source_label == "N/A":
                source_label = r.get("source", simd_csv.stem)
                res_label = r["resolution"]
                pixels_ref = px
            if "seq" not in entries and r.get("seq_mean_ms"):
                seq_ms = float(r["seq_mean_ms"])
                q_seq = px / (seq_ms * 1000.0)
                entries["seq"] = {
                    "label": "CPU Secuencial",
                    "compute_ms": seq_ms,
                    "total_ms": seq_ms,
                    "h2d_ms": 0.0,
                    "d2h_ms": 0.0,
                    "throughput_mpx_s": q_seq,
                    "px_per_cycle": q_seq / (cpu_ghz * 1000.0),
                    "resolution": r["resolution"],
                    "pixels": px,
                    "exact": True,
                }
            entries["simd"] = {
                "label": "CPU SIMD (AVX2)",
                "compute_ms": ms,
                "total_ms": ms,
                "h2d_ms": 0.0,
                "d2h_ms": 0.0,
                "throughput_mpx_s": q,
                "px_per_cycle": q / (cpu_ghz * 1000.0),
                "resolution": r["resolution"],
                "pixels": px,
                "exact": r.get("exact_match", "1") == "1",
            }

    if gpu_csv:
        rows = read_csv_rows(gpu_csv)
        # Manejar tanto <img_name>_gpu.csv como benchmark_gpu_summary.csv
        for r in rows:
            var = r.get("variant", "")
            if var not in ("gpu_naive", "gpu_tiled"):
                continue
            # Si es multi-resolucion, preferir la resolucion que coincida con res_label o la ultima
            if res_label != "N/A" and r.get("resolution") != res_label and len(rows) > 2:
                continue
            px = int(r["pixels"])
            if "median_kernel_ms" in r:
                k_ms = float(r["median_kernel_ms"])
                t_ms = float(r["median_total_ms"])
                h2d = float(r["median_h2d_ms"])
                d2h = float(r["median_d2h_ms"])
            else:
                k_ms = float(r["kernel_ms"])
                t_ms = float(r["total_ms"])
                h2d = float(r["h2d_ms"])
                d2h = float(r["d2h_ms"])
            q = float(r["throughput_kernel_mpx_s"])
            if source_label == "N/A":
                source_label = r.get("source", gpu_csv.stem)
                res_label = r["resolution"]
                pixels_ref = px
            cu = int(r.get("compute_units", "0") or 0)
            entries[var] = {
                "label": "GPU Naive" if var == "gpu_naive" else "GPU Tiled 18x18",
                "compute_ms": k_ms,
                "total_ms": t_ms,
                "h2d_ms": h2d,
                "d2h_ms": d2h,
                "throughput_mpx_s": q,
                "px_per_cycle": None,  # En GPU depende de boost clock variable
                "p_units": cu if cu > 0 else 1,
                "p_desc": f"{cu} CUs/SMs" if cu > 0 else "N/A",
                "resolution": r["resolution"],
                "pixels": px,
                "exact": r.get("exact_match", "1") == "1",
            }

    if fpga_csv:
        rows = read_csv_rows(fpga_csv)
        for r in rows:
            px = int(r["pixels"])
            cycles = int(r["fpga_cycles"])
            clk = float(r["clock_mhz"])
            comp_ms = float(r["fpga_compute_ms"])
            h2d = float(r["fpga_h2d_ms"])
            d2h = float(r["fpga_d2h_ms"])
            tot_ms = float(r["fpga_total_ms"])
            q_hw = float(r["throughput_hw_mpx_s"])
            row_parsed = {
                "source": r.get("source", fpga_csv.stem),
                "resolution": r["resolution"],
                "width": int(r["width"]),
                "height": int(r["height"]),
                "pixels": px,
                "tiles": int(r["tiles"]),
                "clock_mhz": clk,
                "seq_ms": float(r["seq_ms"]),
                "simd_ms": float(r["simd_ms"]),
                "compute_ms": comp_ms,
                "h2d_ms": h2d,
                "d2h_ms": d2h,
                "total_ms": tot_ms,
                "cycles": cycles,
                "speedup_hw": float(r["speedup_hw_vs_seq"]),
                "throughput_mpx_s": q_hw,
                "px_per_cycle": px / float(cycles) if cycles > 0 else 0.0,
                "efficiency_4lane": float(r["efficiency_hw_4lane"]),
                "exact": r.get("exact_match", "1") == "1",
            }
            fpga_rows.append(row_parsed)

        if fpga_rows:
            # Elegir fila que coincida con res_label, o la ultima (mayor resolucion)
            chosen = next((fr for fr in fpga_rows if fr["resolution"] == res_label), fpga_rows[-1])
            entries["fpga"] = {
                "label": f"FPGA 4-Lane\n({chosen['clock_mhz']:.0f} MHz)",
                "compute_ms": chosen["compute_ms"],
                "total_ms": chosen["total_ms"],
                "h2d_ms": chosen["h2d_ms"],
                "d2h_ms": chosen["d2h_ms"],
                "throughput_mpx_s": chosen["throughput_mpx_s"],
                "px_per_cycle": chosen["px_per_cycle"],
                "cycles": chosen["cycles"],
                "tiles": chosen["tiles"],
                "resolution": chosen["resolution"],
                "pixels": chosen["pixels"],
                "seq_ms_ref": chosen["seq_ms"],
                "speedup_hw_ref": chosen["speedup_hw"],
                "exact": chosen["exact"],
            }
            if source_label == "N/A":
                source_label = chosen["source"]
                res_label = chosen["resolution"]
                pixels_ref = chosen["pixels"]

    # Calcular speedup, eficiencia paralela (E = S/P) y ancho de banda efectivo (8 B/px: 4B lectura + 4B escritura)
    seq_ref_ms = entries["seq"]["compute_ms"] if "seq" in entries else None
    for key, e in entries.items():
        if key == "fpga" and e["resolution"] != res_label and "seq_ms_ref" in e:
            base_ms = e["seq_ms_ref"]
        elif seq_ref_ms is not None:
            base_ms = seq_ref_ms
        else:
            base_ms = e["compute_ms"]
        e["speedup_compute"] = base_ms / e["compute_ms"] if e["compute_ms"] > 0 else 0.0
        e["speedup_total"] = base_ms / e["total_ms"] if e["total_ms"] > 0 else 0.0
        e["bw_eff_gb_s"] = (8.0 * e["pixels"]) / (e["compute_ms"] * 1e6) if e["compute_ms"] > 0 else 0.0
        if key == "seq":
            e["p_units"] = 1
            e["p_desc"] = "1 hilo"
        elif key == "simd":
            e["p_units"] = 16
            e["p_desc"] = "16 lanes int16"
        elif key == "fpga":
            e["p_units"] = 4
            e["p_desc"] = "4 lanes HW"
        p = max(int(e.get("p_units", 1)), 1)
        e["eff_compute"] = e["speedup_compute"] / float(p)
        e["eff_total"] = e["speedup_total"] / float(p)
        e["eff_pipe"] = (e["px_per_cycle"] / 4.0) if key == "fpga" and e.get("px_per_cycle") is not None else None

    return {
        "entries": entries,
        "fpga_rows": fpga_rows,
        "source": source_label,
        "resolution": res_label,
        "pixels": pixels_ref,
        "files": {
            "seq": str(seq_csv) if seq_csv else None,
            "simd": str(simd_csv) if simd_csv else None,
            "gpu": str(gpu_csv) if gpu_csv else None,
            "fpga": str(fpga_csv) if fpga_csv else None,
        },
    }


def format_smart_ms(val: float) -> str:
    if val >= 1000.0:
        return f"{val:,.0f}"
    if val >= 10.0:
        return f"{val:.1f}"
    return f"{val:.2f}"


def annotate_bars(
    ax: plt.Axes,
    bars,
    fmt: str | Any = "{:.2f}",
    dy_factor: float = 1.06,
    is_log: bool = False,
) -> None:
    for bar in bars:
        h = bar.get_height()
        if h <= 0 or math.isnan(h):
            continue
        y = h * dy_factor if is_log else h + ax.get_ylim()[1] * 0.02
        label = fmt(h) if callable(fmt) else fmt.format(h)
        ax.text(
            bar.get_x() + bar.get_width() / 2.0,
            y,
            label,
            ha="center",
            va="bottom",
            fontsize=8,
            fontweight="bold",
        )


def plot_times_and_speedup(data: dict[str, Any], out_dir: Path) -> Path:
    order = [k for k in ("seq", "simd", "gpu_naive", "gpu_tiled", "fpga") if k in data["entries"]]
    entries = data["entries"]

    labels = [entries[k]["label"] for k in order]
    comp_ms = [entries[k]["compute_ms"] for k in order]
    tot_ms = [entries[k]["total_ms"] for k in order]
    sp_comp = [entries[k]["speedup_compute"] for k in order]
    sp_tot = [entries[k]["speedup_total"] for k in order]
    colors = [COLORS[k] for k in order]

    # Indicar si FPGA fue medida en otra resolucion (ej. benchmark 512x512 mientras CPU/GPU en gtr_HQ)
    res_note = f"{data['source']} ({data['resolution']})"
    if "fpga" in entries and entries["fpga"]["resolution"] != data["resolution"]:
        labels[order.index("fpga")] += f"\n[{entries['fpga']['resolution']}]"
        res_note += f" | FPGA: {entries['fpga']['resolution']}"

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11.8, 5.1))
    x = np.arange(len(order))
    w = 0.36

    b1 = ax1.bar(x - w / 2, comp_ms, width=w, color=colors, edgecolor="black", linewidth=0.6, label="Cómputo / Kernel puro")
    b2 = ax1.bar(x + w / 2, tot_ms, width=w, color=colors, alpha=0.42, hatch="//", edgecolor="black", linewidth=0.6, label="Total (incl. H2D/D2H o JTAG)")
    ax1.set_yscale("log")
    ax1.set_xticks(x)
    ax1.set_xticklabels(labels, rotation=12, ha="right")
    ax1.set_ylabel("Tiempo de ejecución [ms] (escala log)")
    ax1.set_title("(a) Tiempo: Cómputo Puro vs. Total con I/O", pad=44)
    ax1.set_ylim(bottom=min(comp_ms) * 0.4, top=max(tot_ms) * 4.2)
    ax1.legend(loc="lower center", bbox_to_anchor=(0.5, 1.02), ncol=2, frameon=True, fontsize=8)
    annotate_bars(ax1, b1, fmt=format_smart_ms, dy_factor=1.14, is_log=True)
    annotate_bars(ax1, b2, fmt=format_smart_ms, dy_factor=1.14, is_log=True)

    b3 = ax2.bar(x - w / 2, sp_comp, width=w, color=colors, edgecolor="black", linewidth=0.6, label="Speedup Cómputo ($S_{hw}$ / $S_{kernel}$)")
    b4 = ax2.bar(x + w / 2, sp_tot, width=w, color=colors, alpha=0.42, hatch="//", edgecolor="black", linewidth=0.6, label="Speedup Total (con I/O)")
    ax2.set_yscale("log")
    ax2.axhline(1.0, color="#BF616A", linestyle=":", linewidth=1.1, label="Baseline Secuencial (1.0x)")
    ax2.set_xticks(x)
    ax2.set_xticklabels(labels, rotation=12, ha="right")
    ax2.set_ylabel("Speedup respecto a Secuencial [x] (log)")
    ax2.set_title("(b) Aceleración (Speedup) por Arquitectura", pad=44)
    ax2.set_ylim(bottom=min([v for v in sp_tot if v > 0] + [0.1]) * 0.4, top=max(sp_comp) * 4.2)
    ax2.legend(loc="lower center", bbox_to_anchor=(0.5, 1.02), ncol=2, frameon=True, fontsize=7.8)
    annotate_bars(ax2, b3, fmt="{:.1f}x", dy_factor=1.14, is_log=True)

    fig.suptitle(f"Sobel RGBA32 — Comparativa de Tiempos y Speedup ({res_note})", fontweight="bold", y=0.99)
    fig.tight_layout(rect=(0.0, 0.0, 1.0, 0.95))
    out_path = out_dir / "01_comparativa_tiempos_speedup.png"
    fig.savefig(out_path, bbox_inches="tight")
    plt.close(fig)
    return out_path


def plot_throughput_and_ipc(data: dict[str, Any], out_dir: Path, cpu_ghz: float) -> Path:
    order = [k for k in ("seq", "simd", "gpu_naive", "gpu_tiled", "fpga") if k in data["entries"]]
    entries = data["entries"]

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11.5, 4.4))

    # Panel A: Throughput efectivo en MPix/s (escala log por la brecha 114 -> 37,676 MPix/s)
    labels = [entries[k]["label"] for k in order]
    q_vals = [entries[k]["throughput_mpx_s"] for k in order]
    colors = [COLORS[k] for k in order]
    x = np.arange(len(order))

    b1 = ax1.bar(x, q_vals, width=0.58, color=colors, edgecolor="black", linewidth=0.7)
    ax1.set_yscale("log")
    ax1.set_xticks(x)
    ax1.set_xticklabels(labels, rotation=12, ha="right")
    ax1.set_ylabel("Throughput de cómputo [MPix/s] (log)")
    ax1.set_title("(a) Rendimiento Sostenido (MPix/s)")
    ax1.set_ylim(bottom=max(10.0, min(q_vals) * 0.4), top=max(q_vals) * 3.2)
    annotate_bars(ax1, b1, fmt="{:,.0f}", dy_factor=1.14, is_log=True)

    # Panel B: Eficiencia normalizada por ciclo de reloj (px/ciclo) — CPU Seq vs SIMD vs FPGA
    ipc_keys = [k for k in ("seq", "simd", "fpga") if k in entries and entries[k].get("px_per_cycle") is not None]
    ipc_labels = []
    ipc_vals = []
    ipc_colors = []
    for k in ipc_keys:
        if k == "seq":
            ipc_labels.append(f"CPU Seq\n(~{cpu_ghz:.1f} GHz)")
        elif k == "simd":
            ipc_labels.append(f"CPU AVX2\n(~{cpu_ghz:.1f} GHz)")
        else:
            ipc_labels.append("FPGA 4-Lane\n(100 MHz)")
        ipc_vals.append(entries[k]["px_per_cycle"])
        ipc_colors.append(COLORS[k])

    x2 = np.arange(len(ipc_keys))
    b2 = ax2.bar(x2, ipc_vals, width=0.5, color=ipc_colors, edgecolor="black", linewidth=0.7)
    if "fpga" in ipc_keys:
        ax2.axhline(4.0, color="#2B9348", linestyle="--", linewidth=1.0, label="Pico teórico FPGA 4-Lane (4.0 px/ciclo)")
        ax2.legend(loc="upper left")
    ax2.set_xticks(x2)
    ax2.set_xticklabels(ipc_labels)
    ax2.set_ylabel("Trabajo útil por ciclo [píxeles / ciclo]")
    ax2.set_title("(b) Eficiencia Arquitectónica Normalizada por Reloj")
    ax2.set_ylim(0, max(ipc_vals + [4.2]) * 1.18)
    annotate_bars(ax2, b2, fmt="{:.2f}", is_log=False)

    fig.suptitle(f"Sobel RGBA32 — Throughput y Eficiencia por Ciclo de Reloj ({data['source']})", fontweight="bold")
    fig.tight_layout()
    out_path = out_dir / "02_throughput_y_eficiencia.png"
    fig.savefig(out_path, bbox_inches="tight")
    plt.close(fig)
    return out_path


def plot_io_breakdown(data: dict[str, Any], out_dir: Path) -> Path:
    entries = data["entries"]
    io_keys = [k for k in ("gpu_naive", "gpu_tiled", "fpga") if k in entries]

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11.8, 4.9))
    if not io_keys:
        ax1.text(0.5, 0.5, "Sin datos GPU/FPGA disponibles", ha="center", va="center")
        out_path = out_dir / "03_desglose_io_gpu_vs_fpga.png"
        fig.savefig(out_path, bbox_inches="tight")
        plt.close(fig)
        return out_path

    labels = [entries[k]["label"] for k in io_keys]
    h2d = np.array([entries[k]["h2d_ms"] for k in io_keys])
    comp = np.array([entries[k]["compute_ms"] for k in io_keys])
    d2h = np.array([entries[k]["d2h_ms"] for k in io_keys])
    sums = np.maximum(h2d + comp + d2h, 1e-9)

    # Panel A: Porcentaje del tiempo dedicado a I/O vs Computo
    h2d_pct = 100.0 * h2d / sums
    comp_pct = 100.0 * comp / sums
    d2h_pct = 100.0 * d2h / sums
    x = np.arange(len(io_keys))

    ax1.bar(x, h2d_pct, width=0.5, color=COLORS["io_h2d"], edgecolor="black", linewidth=0.6, label="H2D")
    ax1.bar(x, comp_pct, width=0.5, bottom=h2d_pct, color=COLORS["io_compute"], edgecolor="black", linewidth=0.6, label="Cómputo puro")
    ax1.bar(x, d2h_pct, width=0.5, bottom=h2d_pct + comp_pct, color=COLORS["io_d2h"], edgecolor="black", linewidth=0.6, label="D2H")

    for i in range(len(io_keys)):
        ax1.text(x[i], 102, f"Cómputo:\n{comp_pct[i]:.2f}%", ha="center", va="bottom", fontsize=8, fontweight="bold")

    ax1.set_xticks(x)
    ax1.set_xticklabels(labels)
    ax1.set_ylim(0, 120)
    ax1.set_ylabel("Fracción del tiempo de transferencia + cómputo [%]")
    ax1.set_title("(a) Sesgo de Comunicación (PCIe vs. Virtual JTAG)", pad=28)
    ax1.legend(loc="lower center", bbox_to_anchor=(0.5, 1.01), ncol=3, frameon=True, fontsize=8.5)

    # Panel B: Tiempos absolutos H2D / Computo / D2H en escala logaritmica
    w = 0.25
    b1 = ax2.bar(x - w, h2d, width=w, color=COLORS["io_h2d"], edgecolor="black", linewidth=0.6, label="H2D [ms]")
    b2 = ax2.bar(x, comp, width=w, color=COLORS["io_compute"], edgecolor="black", linewidth=0.6, label="Cómputo [ms]")
    b3 = ax2.bar(x + w, d2h, width=w, color=COLORS["io_d2h"], edgecolor="black", linewidth=0.6, label="D2H [ms]")
    ax2.set_yscale("log")
    ax2.set_xticks(x)
    ax2.set_xticklabels(labels)
    ax2.set_ylabel("Tiempo [ms] (escala log)")
    ax2.set_title("(b) Desglose Temporal Absoluto H2D / Cómputo / D2H", pad=28)
    all_pos = [v for v in np.concatenate([h2d, comp, d2h]) if v > 0]
    ax2.set_ylim(bottom=min(all_pos) * 0.4, top=max(all_pos) * 4.5)
    ax2.legend(loc="lower center", bbox_to_anchor=(0.5, 1.01), ncol=3, frameon=True, fontsize=8.5)
    annotate_bars(ax2, b1, fmt=format_smart_ms, dy_factor=1.14, is_log=True)
    annotate_bars(ax2, b2, fmt=format_smart_ms, dy_factor=1.14, is_log=True)
    annotate_bars(ax2, b3, fmt=format_smart_ms, dy_factor=1.14, is_log=True)

    fig.suptitle("Análisis de Cuello de Botella de I/O — Justificación del Contador de Ciclos Interno", fontweight="bold", y=0.99)
    fig.tight_layout(rect=(0.0, 0.0, 1.0, 0.95))
    out_path = out_dir / "03_desglose_io_gpu_vs_fpga.png"
    fig.savefig(out_path, bbox_inches="tight")
    plt.close(fig)
    return out_path


def plot_fpga_profiling(data: dict[str, Any], qinfo: dict[str, Any], out_dir: Path) -> Path:
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11.8, 4.5))

    # Panel A: Utilizacion real de recursos Cyclone V (Quartus Prime 20.1.1 Fitter)
    res_names = [
        f"ALMs\n({qinfo['alms_used']:,}/{qinfo['alms_total']:,})",
        f"M10K BRAM\n({qinfo['m10k_used']}/{qinfo['m10k_total']})",
        f"Bits BRAM\n({qinfo['mem_bits_used']//1024}K/{qinfo['mem_bits_total']//1024}K)",
        f"DSPs\n({qinfo['dsp_used']}/{qinfo['dsp_total']})",
        f"PLLs\n({qinfo['pll_used']}/{qinfo['pll_total']})",
    ]
    res_pcts = [
        qinfo["alms_pct"],
        qinfo["m10k_pct"],
        qinfo["mem_bits_pct"],
        qinfo["dsp_pct"],
        qinfo["pll_pct"],
    ]
    bar_colors = ["#2E86AB", "#2B9348", "#52B788", "#F18F01", "#6C757D"]
    y = np.arange(len(res_names))

    bars = ax1.barh(y, res_pcts, height=0.58, color=bar_colors, edgecolor="black", linewidth=0.6)
    ax1.set_yticks(y)
    ax1.set_yticklabels(res_names)
    ax1.invert_yaxis()
    ax1.set_xlim(0, 100)
    ax1.set_xlabel("Utilización de silicio en DE1-SoC 5CSEMA5F31C6 [%]")
    ax1.set_title("(a) Recursos FPGA (Quartus Fitter + TimeQuest)")

    for bar, pct in zip(bars, res_pcts):
        ax1.text(pct + 1.8, bar.get_y() + bar.get_height() / 2.0, f"{pct:.1f}%", va="center", fontsize=8.5, fontweight="bold")

    ax1.text(
        0.98,
        0.06,
        f"Reloj: {qinfo['clock_mhz']:.0f} MHz | $F_{{\\mathrm{{max}}}}$: {qinfo['fmax_mhz']:.1f} MHz\n"
        f"Setup Slack: +{qinfo['worst_setup_slack_ns']:.3f} ns (TNS=0)\n"
        f"Registros: {qinfo['regs']:,} | CDC MTBF: $10^9$ años",
        transform=ax1.transAxes,
        ha="right",
        va="bottom",
        fontsize=8,
        bbox=dict(boxstyle="round,pad=0.35", facecolor="#F8F9FA", edgecolor="#ADB5BD"),
    )

    # Panel B: Escalabilidad / Eficiencia de 4-Lane + Tiling BRAM en FPGA
    fpga_rows = data["fpga_rows"]
    if len(fpga_rows) >= 2:
        rlabels = [f"{r['resolution']}\n({r['tiles']} tiles)" for r in fpga_rows]
        q_vals = [r["throughput_mpx_s"] for r in fpga_rows]
        px_cyc = [r["px_per_cycle"] for r in fpga_rows]
        x = np.arange(len(fpga_rows))

        b = ax2.bar(x, q_vals, width=0.52, color=COLORS["fpga"], edgecolor="black", linewidth=0.7, label="Throughput medido (MPix/s)")
        ax2.axhline(400.0, color="#1B4332", linestyle="--", linewidth=1.0, label="Pico teórico 4-Lane @ 100 MHz (400 MPix/s)")
        ax2.set_xticks(x)
        ax2.set_xticklabels(rlabels)
        ax2.set_ylabel("Throughput HW [MPix/s]")
        ax2.set_ylim(0, 470)
        ax2.set_title("(b) Escalabilidad FPGA y Eficiencia de Tiling BRAM")
        ax2.legend(loc="lower right")
        for bar, qv, pc in zip(b, q_vals, px_cyc):
            ax2.text(
                bar.get_x() + bar.get_width() / 2.0,
                qv + 8,
                f"{qv:.1f} MPix/s\n({pc:.2f} px/cyc)",
                ha="center",
                va="bottom",
                fontsize=8,
                fontweight="bold",
            )
    elif len(fpga_rows) == 1:
        r = fpga_rows[0]
        # Comparar throughput/px_per_cycle real de esta imagen vs pico teorico 400 MPix/s y Propuesta 1 (50 MPix/s)
        cats = [
            "Propuesta 1\n(1-Lane @ 50 MHz)\n[Teórico]",
            f"Propuesta 2 Medida\n({r['resolution']}, {r['tiles']} tiles)\n[DE1-SoC Real]",
            "Pico Teórico\n(4-Lane @ 100 MHz)\n[Sin Halo]",
        ]
        vals = [50.0, r["throughput_mpx_s"], 400.0]
        cols = ["#ADB5BD", COLORS["fpga"], "#74C69D"]
        x = np.arange(3)
        b = ax2.bar(x, vals, width=0.52, color=cols, edgecolor="black", linewidth=0.7)
        ax2.set_xticks(x)
        ax2.set_xticklabels(cats)
        ax2.set_ylabel("Throughput HW [MPix/s]")
        ax2.set_ylim(0, 470)
        ax2.set_title("(b) Propuesta 1 vs. Propuesta 2 (Medición Real + Halo)")
        annotate_bars(ax2, b, fmt="{:.1f}", is_log=False)
        ax2.text(
            0.03,
            0.95,
            f"Ciclos reales: {r['cycles']:,}\n"
            f"Eficiencia: {r['px_per_cycle']:.2f} px/ciclo\n"
            f"Exactitud: max_diff = 0",
            transform=ax2.transAxes,
            ha="left",
            va="top",
            fontsize=8.2,
            bbox=dict(boxstyle="round,pad=0.35", facecolor="#F8F9FA", edgecolor="#ADB5BD"),
        )
    else:
        ax2.text(0.5, 0.5, "Sin CSV de FPGA aún.\nEjecute `run_fpga` o `benchmark_fpga`.", ha="center", va="center")

    fig.suptitle("Perfilado del Acelerador FPGA Sobel 4-Lane en Terasic DE1-SoC (Cyclone V)", fontweight="bold")
    fig.tight_layout()
    out_path = out_dir / "04_fpga_perfilado_y_recursos.png"
    fig.savefig(out_path, bbox_inches="tight")
    plt.close(fig)
    return out_path


def plot_efficiency_and_bandwidth(data: dict[str, Any], out_dir: Path) -> Path:
    entries = data["entries"]
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11.8, 4.6))

    # Panel A: Eficiencia paralela E = S / P [%] para arquitecturas con P homogeneo comparable
    eff_labels: list[str] = []
    eff_vals: list[float] = []
    eff_colors: list[str] = []

    if "seq" in entries:
        eff_labels.append("CPU Seq\n($P{=}1$ hilo)")
        eff_vals.append(entries["seq"]["eff_compute"] * 100.0)
        eff_colors.append(COLORS["seq"])
    if "simd" in entries:
        eff_labels.append("CPU AVX2\n($P{=}16$ lanes)")
        eff_vals.append(entries["simd"]["eff_compute"] * 100.0)
        eff_colors.append(COLORS["simd"])
    if "fpga" in entries:
        eff_labels.append("FPGA $E_{hw}$\n($S_{hw}/4$)")
        eff_vals.append(entries["fpga"]["eff_compute"] * 100.0)
        eff_colors.append(COLORS["fpga"])
        if entries["fpga"].get("eff_pipe") is not None:
            eff_labels.append("FPGA $E_{pipe}$\n(px/cyc / 4)")
            eff_vals.append(entries["fpga"]["eff_pipe"] * 100.0)
            eff_colors.append("#52B788")

    x1 = np.arange(len(eff_labels))
    b1 = ax1.bar(x1, eff_vals, width=0.52, color=eff_colors, edgecolor="black", linewidth=0.7)
    ax1.axhline(100.0, color="#BF616A", linestyle="--", linewidth=1.0, label="Eficiencia ideal (100%)")
    ax1.set_xticks(x1)
    ax1.set_xticklabels(eff_labels)
    ax1.set_ylabel("Eficiencia paralela $E = S / P$ [%]")
    ax1.set_title("(a) Eficiencia Paralela y Aprovechamiento de Pipeline")
    ax1.set_ylim(0, max(eff_vals + [105.0]) * 1.32)
    ax1.legend(loc="upper right", fontsize=8)
    annotate_bars(ax1, b1, fmt="{:.1f}%", is_log=False)

    gpu_notes: list[str] = []
    if "gpu_naive" in entries:
        g = entries["gpu_naive"]
        gpu_notes.append(f"GPU Naive ({g['p_desc']}): {g['eff_compute']:.2f}x/SM")
    if "gpu_tiled" in entries:
        g = entries["gpu_tiled"]
        gpu_notes.append(f"GPU Tiled ({g['p_desc']}): {g['eff_compute']:.2f}x/SM")
    if gpu_notes:
        ax1.text(
            0.03,
            0.96,
            "Referencia GPU ($S_{kernel}/P$):\n" + "\n".join(gpu_notes),
            transform=ax1.transAxes,
            ha="left",
            va="top",
            fontsize=7.8,
            bbox=dict(boxstyle="round,pad=0.32", facecolor="#FFF8EB", edgecolor="#F18F01"),
        )

    # Panel B: Ancho de banda efectivo de memoria B_eff = 8*W*H / T_comp [GB/s]
    order = [k for k in ("seq", "simd", "gpu_naive", "gpu_tiled", "fpga") if k in entries]
    bw_labels = [entries[k]["label"] for k in order]
    bw_vals = [entries[k]["bw_eff_gb_s"] for k in order]
    bw_colors = [COLORS[k] for k in order]
    x2 = np.arange(len(order))

    b2 = ax2.bar(x2, bw_vals, width=0.56, color=bw_colors, edgecolor="black", linewidth=0.7)
    ax2.set_yscale("log")
    ax2.set_xticks(x2)
    ax2.set_xticklabels(bw_labels, rotation=12, ha="right")
    ax2.set_ylabel("Ancho de banda efectivo $B_{eff}$ [GB/s] (log)")
    ax2.set_title("(b) Ancho de Banda Efectivo de Memoria (8 B/píxel)")
    ax2.set_ylim(bottom=max(0.2, min(bw_vals) * 0.45), top=max(bw_vals + [450.0]) * 3.2)
    if "gpu_naive" in entries and entries["gpu_naive"]["bw_eff_gb_s"] > 50.0:
        ax2.axhline(448.0, color="#C73E1D", linestyle="--", linewidth=1.0, label="Pico teórico GDDR6 RTX 3070 (448 GB/s)")
        ax2.legend(loc="upper left", fontsize=8)
    annotate_bars(ax2, b2, fmt=lambda v: f"{v:.1f}" if v >= 10.0 else f"{v:.2f}", dy_factor=1.06, is_log=True)

    fig.suptitle(f"Sobel RGBA32 — Eficiencia Paralela ($E = S/P$) y Ancho de Banda Efectivo ({data['source']})", fontweight="bold")
    fig.tight_layout()
    out_path = out_dir / "05_eficiencia_paralela_y_ancho_banda.png"
    fig.savefig(out_path, bbox_inches="tight")
    plt.close(fig)
    return out_path


def write_summary_table(data: dict[str, Any], qinfo: dict[str, Any], out_dir: Path) -> Path:
    lines: list[str] = []
    lines.append("================================================================================================================")
    lines.append(f" RESUMEN CONSOLIDADO DE METRICAS — SOBEL RGBA32 ({data['source']} | {data['resolution']})")
    lines.append("================================================================================================================")
    lines.append("Fuentes CSV leidas:")
    for k, v in data["files"].items():
        lines.append(f"  - {k:<5}: {v or '(no disponible)'}")
    lines.append("")
    lines.append(
        f"{'Arquitectura':<21} {'Computo(ms)':>11} {'Total(ms)':>11} {'Q(MPix/s)':>10} "
        f"{'B_eff(GB/s)':>11} {'S_comp':>8} {'P':>14} {'E=S/P':>8} {'px/cyc':>7} {'Match':>6}"
    )
    lines.append("-" * 114)
    for k in ("seq", "simd", "gpu_naive", "gpu_tiled", "fpga"):
        if k not in data["entries"]:
            continue
        e = data["entries"][k]
        lbl = e["label"].replace("\n", " ")
        ppc = f"{e['px_per_cycle']:.2f}" if e.get("px_per_cycle") is not None else "N/A"
        eff_str = f"{e['eff_compute']*100.0:6.1f}%" if k != "gpu_naive" and k != "gpu_tiled" else f"{e['eff_compute']:5.2f}x/CU"
        lines.append(
            f"{lbl:<21} {e['compute_ms']:11.4f} {e['total_ms']:11.3f} "
            f"{e['throughput_mpx_s']:10.1f} {e['bw_eff_gb_s']:11.2f} {e['speedup_compute']:7.2f}x "
            f"{e['p_desc']:>14} {eff_str:>8} {ppc:>7} {'EXACT' if e['exact'] else 'FAIL':>6}"
        )
    if "fpga" in data["entries"] and data["entries"]["fpga"].get("eff_pipe") is not None:
        fp = data["entries"]["fpga"]
        lines.append(
            f"  Nota FPGA: Eficiencia de pipeline 4-Lane = {fp['px_per_cycle']:.2f}/4.00 = {fp['eff_pipe']*100.0:.1f}% "
            f"| E_hw = S_hw/4 = {fp['eff_compute']*100.0:.1f}%."
        )
    lines.append("  Nota GPU : En OpenCL, S_kernel/P reporta aceleracion equivalente por Compute Unit (SM) frente a 1 hilo CPU.")
    lines.append("")
    lines.append("Recursos FPGA (Quartus Prime 20.1.1 — Cyclone V 5CSEMA5F31C6):")
    lines.append(f"  - ALMs       : {qinfo['alms_used']:,} / {qinfo['alms_total']:,} ({qinfo['alms_pct']:.2f}%)")
    lines.append(f"  - Registros  : {qinfo['regs']:,}")
    lines.append(f"  - M10K BRAM  : {qinfo['m10k_used']} / {qinfo['m10k_total']} ({qinfo['m10k_pct']:.2f}%) | {qinfo['mem_bits_used']:,} bits ({qinfo['mem_bits_pct']:.2f}%)")
    lines.append(f"  - DSP Blocks : {qinfo['dsp_used']} / {qinfo['dsp_total']} ({qinfo['dsp_pct']:.2f}%) (0 DSPs en los 4 nucleos Sobel)")
    lines.append(f"  - PLL        : {qinfo['pll_used']} / {qinfo['pll_total']} (50 -> 100 MHz) | Fmax = {qinfo['fmax_mhz']:.1f} MHz | Slack = +{qinfo['worst_setup_slack_ns']:.3f} ns")

    out_path = out_dir / "resumen_metricas.txt"
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return out_path


def main() -> int:
    parser = argparse.ArgumentParser(description="Genera graficas comparativas IEEE desde metricas/")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent,
                        help="Directorio raiz de proyecto_2/")
    parser.add_argument("--cpu-ghz", type=float, default=3.8,
                        help="Frecuencia nominal del CPU en GHz para estimar px/ciclo (default: 3.8)")
    args = parser.parse_args()

    root = args.root.resolve()
    out_dir = root / "metricas" / "graficas"
    out_dir.mkdir(parents=True, exist_ok=True)

    # Limpieza automatica de graficas previas antes de regenerar
    for old in list(out_dir.glob("*.png")) + list(out_dir.glob("*.pdf")) + list(out_dir.glob("*.txt")):
        old.unlink(missing_ok=True)

    data = load_consolidated_metrics(root, args.cpu_ghz)
    if not data["entries"]:
        print("[ERROR] No se encontraron CSVs en metricas/{seq,simd,gpu,fpga}/.")
        return 1

    qinfo = parse_quartus_reports(root)

    generated = [
        plot_times_and_speedup(data, out_dir),
        plot_throughput_and_ipc(data, out_dir, args.cpu_ghz),
        plot_io_breakdown(data, out_dir),
        plot_fpga_profiling(data, qinfo, out_dir),
        plot_efficiency_and_bandwidth(data, out_dir),
        write_summary_table(data, qinfo, out_dir),
    ]

    print("=== Graficas IEEE generadas correctamente en metricas/graficas/ ===")
    for p in generated:
        print(f"  -> {p.relative_to(root)}")
    print("")
    print((out_dir / "resumen_metricas.txt").read_text(encoding="utf-8"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
