#!/usr/bin/env python3
"""
Formal Power Outage Report generator.

Takes the outages.csv logged by the ESP32 monitor and produces a professional
PDF for a given month -- the kind of document you can attach to a utility
service-credit request or a state Public Utility Commission reliability
complaint. It is a factual log, not a novelty invoice.

CSV columns expected (as written by the firmware):
    start_iso,end_iso,start_epoch,end_epoch,duration_s

Usage:
    python outage_report.py outages.csv \
        --month 2026-06 \
        --name "Robi Example" \
        --address "123 Example St, St. George, UT 84770" \
        --account "1234567890" \
        --utility "Rocky Mountain Power" \
        --out june_2026_outage_report.pdf

Only the CSV is required; every other field has a sensible default.
"""

import argparse
import csv
import datetime as dt

from reportlab.lib import colors
from reportlab.lib.pagesizes import letter
from reportlab.lib.styles import getSampleStyleSheet, ParagraphStyle
from reportlab.lib.units import inch
from reportlab.platypus import (SimpleDocTemplate, Paragraph, Spacer, Table,
                                TableStyle)


def load_events(path, month):
    """Return outage rows whose start falls within the given YYYY-MM (or all)."""
    events = []
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            try:
                start = dt.datetime.fromtimestamp(int(row["start_epoch"]))
                end = dt.datetime.fromtimestamp(int(row["end_epoch"]))
                dur = int(row["duration_s"])
            except (KeyError, ValueError):
                continue
            if month and start.strftime("%Y-%m") != month:
                continue
            events.append({"start": start, "end": end, "dur": dur})
    events.sort(key=lambda e: e["start"])
    return events


def fmt_dur(secs):
    h, r = divmod(int(secs), 3600)
    m, s = divmod(r, 60)
    if h:
        return f"{h}h {m}m {s}s"
    if m:
        return f"{m}m {s}s"
    return f"{s}s"


def build(events, args):
    styles = getSampleStyleSheet()
    styles.add(ParagraphStyle("Small", parent=styles["Normal"], fontSize=8,
                              textColor=colors.grey))
    styles.add(ParagraphStyle("Field", parent=styles["Normal"], fontSize=10,
                              leading=15))

    doc = SimpleDocTemplate(args.out, pagesize=letter,
                            topMargin=0.9 * inch, bottomMargin=0.8 * inch,
                            leftMargin=0.9 * inch, rightMargin=0.9 * inch,
                            title="Power Outage Report")
    story = []

    # --- Header ---
    story.append(Paragraph("Electric Service Interruption Report", styles["Title"]))
    period = args.month or "All records"
    if args.month:
        first = dt.datetime.strptime(args.month, "%Y-%m")
        period = first.strftime("%B %Y")
    story.append(Paragraph(f"Reporting period: <b>{period}</b>", styles["Field"]))
    story.append(Paragraph(
        f"Generated {dt.datetime.now().strftime('%Y-%m-%d %H:%M')} "
        "from continuous automated monitoring.", styles["Small"]))
    story.append(Spacer(1, 16))

    # --- Two-column parties block ---
    parties = Table([
        [Paragraph("<b>Customer of record</b>", styles["Field"]),
         Paragraph("<b>Utility</b>", styles["Field"])],
        [Paragraph(f"{args.name}<br/>{args.address}<br/>"
                   f"Account: {args.account}", styles["Field"]),
         Paragraph(f"{args.utility}", styles["Field"])],
    ], colWidths=[3.3 * inch, 3.3 * inch])
    parties.setStyle(TableStyle([
        ("VALIGN", (0, 0), (-1, -1), "TOP"),
        ("BOTTOMPADDING", (0, 0), (-1, 0), 4),
        ("LINEBELOW", (0, 0), (-1, 0), 0.5, colors.grey),
    ]))
    story.append(parties)
    story.append(Spacer(1, 20))

    # --- Summary metrics ---
    n = len(events)
    total = sum(e["dur"] for e in events)
    longest = max((e["dur"] for e in events), default=0)
    mean = total / n if n else 0

    # Availability over the reporting month (or observed span if "all")
    if args.month:
        first = dt.datetime.strptime(args.month, "%Y-%m")
        nxt = (first.replace(day=28) + dt.timedelta(days=4)).replace(day=1)
        span = (nxt - first).total_seconds()
    else:
        span = ((events[-1]["end"] - events[0]["start"]).total_seconds()
                if events else 0)
    avail = (1 - total / span) * 100 if span else 100.0

    summary = Table([
        ["Interruptions", "Total time off", "Longest", "Avg duration", "Availability"],
        [str(n), fmt_dur(total), fmt_dur(longest), fmt_dur(mean), f"{avail:.3f}%"],
    ], colWidths=[1.32 * inch] * 5)
    summary.setStyle(TableStyle([
        ("FONTNAME", (0, 0), (-1, 0), "Helvetica-Bold"),
        ("FONTSIZE", (0, 0), (-1, -1), 10),
        ("BACKGROUND", (0, 0), (-1, 0), colors.HexColor("#1f3a5f")),
        ("TEXTCOLOR", (0, 0), (-1, 0), colors.white),
        ("ALIGN", (0, 0), (-1, -1), "CENTER"),
        ("ROWBACKGROUNDS", (0, 1), (-1, -1), [colors.HexColor("#eef2f7")]),
        ("TOPPADDING", (0, 0), (-1, -1), 7),
        ("BOTTOMPADDING", (0, 0), (-1, -1), 7),
        ("GRID", (0, 0), (-1, -1), 0.5, colors.HexColor("#cfd8e3")),
    ]))
    story.append(summary)
    story.append(Spacer(1, 22))

    # --- Detailed table ---
    story.append(Paragraph("Interruption detail", styles["Heading2"]))
    data = [["#", "Date", "Off at", "Restored at", "Duration"]]
    for i, e in enumerate(events, 1):
        data.append([
            str(i),
            e["start"].strftime("%Y-%m-%d"),
            e["start"].strftime("%H:%M:%S"),
            e["end"].strftime("%H:%M:%S")
            + ("" if e["end"].date() == e["start"].date()
               else e["end"].strftime(" (+%m-%d)")),
            fmt_dur(e["dur"]),
        ])
    if not events:
        data.append(["-", "No interruptions recorded", "", "", ""])

    detail = Table(data, colWidths=[0.5*inch, 1.5*inch, 1.4*inch, 1.7*inch, 1.5*inch],
                   repeatRows=1)
    detail.setStyle(TableStyle([
        ("FONTNAME", (0, 0), (-1, 0), "Helvetica-Bold"),
        ("FONTSIZE", (0, 0), (-1, -1), 9.5),
        ("BACKGROUND", (0, 0), (-1, 0), colors.HexColor("#1f3a5f")),
        ("TEXTCOLOR", (0, 0), (-1, 0), colors.white),
        ("ROWBACKGROUNDS", (0, 1), (-1, -1),
         [colors.white, colors.HexColor("#eef2f7")]),
        ("ALIGN", (0, 0), (0, -1), "CENTER"),
        ("ALIGN", (4, 0), (4, -1), "RIGHT"),
        ("GRID", (0, 0), (-1, -1), 0.5, colors.HexColor("#cfd8e3")),
        ("TOPPADDING", (0, 0), (-1, -1), 5),
        ("BOTTOMPADDING", (0, 0), (-1, -1), 5),
    ]))
    story.append(detail)
    story.append(Spacer(1, 20))

    # --- Methodology / statement ---
    story.append(Paragraph("Methodology", styles["Heading2"]))
    story.append(Paragraph(
        "Interruptions were recorded automatically by a dedicated monitoring "
        "device continuously powered by battery backup at the service address. "
        "The device senses the presence of utility voltage at a standard "
        "receptacle; loss of voltage for longer than the debounce threshold is "
        "logged as an interruption, with restoration logged when voltage returns. "
        "Timestamps are synchronized to network time (NTP) and maintained by the "
        "device's real-time clock during interruptions. Events shorter than a few "
        "seconds are excluded to avoid counting transient flicker.",
        styles["Field"]))
    story.append(Spacer(1, 24))

    story.append(Paragraph(
        "I certify that the above record was produced by automated monitoring "
        "and accurately reflects the electric service interruptions observed at "
        "the service address during the reporting period.", styles["Field"]))
    story.append(Spacer(1, 34))
    story.append(Paragraph("Signature: ______________________________    "
                           "Date: ____________", styles["Field"]))

    doc.build(story)
    print(f"Wrote {args.out}  ({n} interruptions, {fmt_dur(total)} total)")


def main():
    p = argparse.ArgumentParser(description="Generate a formal monthly outage report PDF.")
    p.add_argument("csv", help="outages.csv from the monitor")
    p.add_argument("--month", help="filter to YYYY-MM (omit for all records)")
    p.add_argument("--name", default="[Customer name]")
    p.add_argument("--address", default="[Service address]")
    p.add_argument("--account", default="[Account number]")
    p.add_argument("--utility", default="[Utility company]")
    p.add_argument("--out", default="outage_report.pdf")
    args = p.parse_args()

    events = load_events(args.csv, args.month)
    build(events, args)


if __name__ == "__main__":
    main()
