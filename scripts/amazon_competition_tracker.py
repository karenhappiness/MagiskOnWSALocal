#!/usr/bin/env python3
"""
Amazon 单品竞争/饱和度日追踪工具

用途：
1) 每天写入同一 ASIN 的关键投放数据
2) 自动计算竞争强度指数、市场饱和度指数
3) 输出“是否提高广告竞价”的建议

仅依赖 Python 标准库。
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import math
import sqlite3
from dataclasses import dataclass
from pathlib import Path
from statistics import median
from typing import Any


SCHEMA_SQL = """
CREATE TABLE IF NOT EXISTS daily_metrics (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    date TEXT NOT NULL,
    asin TEXT NOT NULL,
    top_of_search_cpc REAL,
    competitors_count INTEGER,
    serp_ad_slots INTEGER,
    organic_rank INTEGER,
    impressions INTEGER,
    clicks INTEGER,
    orders INTEGER,
    sales REAL,
    ctr REAL,
    cvr REAL,
    acos REAL,
    note TEXT,
    created_at TEXT NOT NULL DEFAULT (datetime('now')),
    UNIQUE(date, asin)
);

CREATE INDEX IF NOT EXISTS idx_daily_metrics_asin_date
ON daily_metrics(asin, date);
"""


@dataclass
class DailyMetric:
    date: str
    asin: str
    top_of_search_cpc: float | None = None
    competitors_count: int | None = None
    serp_ad_slots: int | None = None
    organic_rank: int | None = None
    impressions: int | None = None
    clicks: int | None = None
    orders: int | None = None
    sales: float | None = None
    ctr: float | None = None
    cvr: float | None = None
    acos: float | None = None
    note: str | None = None


def ensure_db(conn: sqlite3.Connection) -> None:
    conn.executescript(SCHEMA_SQL)
    conn.commit()


def parse_date(date_str: str) -> str:
    return dt.date.fromisoformat(date_str).isoformat()


def validate_metric(metric: DailyMetric) -> None:
    parse_date(metric.date)
    if not metric.asin.strip():
        raise ValueError("asin 不能为空")


def upsert_metric(conn: sqlite3.Connection, metric: DailyMetric) -> None:
    validate_metric(metric)
    conn.execute(
        """
        INSERT INTO daily_metrics (
            date, asin, top_of_search_cpc, competitors_count, serp_ad_slots,
            organic_rank, impressions, clicks, orders, sales, ctr, cvr, acos, note
        ) VALUES (
            :date, :asin, :top_of_search_cpc, :competitors_count, :serp_ad_slots,
            :organic_rank, :impressions, :clicks, :orders, :sales, :ctr, :cvr, :acos, :note
        )
        ON CONFLICT(date, asin) DO UPDATE SET
            top_of_search_cpc=excluded.top_of_search_cpc,
            competitors_count=excluded.competitors_count,
            serp_ad_slots=excluded.serp_ad_slots,
            organic_rank=excluded.organic_rank,
            impressions=excluded.impressions,
            clicks=excluded.clicks,
            orders=excluded.orders,
            sales=excluded.sales,
            ctr=excluded.ctr,
            cvr=excluded.cvr,
            acos=excluded.acos,
            note=excluded.note
        """,
        metric.__dict__,
    )
    conn.commit()


def fetch_history(conn: sqlite3.Connection, asin: str, end_date: str, days: int) -> list[sqlite3.Row]:
    end = dt.date.fromisoformat(end_date)
    start = end - dt.timedelta(days=days - 1)
    conn.row_factory = sqlite3.Row
    rows = conn.execute(
        """
        SELECT *
        FROM daily_metrics
        WHERE asin = ?
          AND date BETWEEN ? AND ?
        ORDER BY date ASC
        """,
        (asin, start.isoformat(), end.isoformat()),
    ).fetchall()
    return rows


def latest_row(rows: list[sqlite3.Row]) -> sqlite3.Row:
    if not rows:
        raise ValueError("没有可用数据，请先 add 至少 1 条记录")
    return rows[-1]


def _safe_list(rows: list[sqlite3.Row], key: str) -> list[float]:
    out: list[float] = []
    for r in rows:
        val = r[key]
        if val is not None:
            out.append(float(val))
    return out


def _minmax_norm(value: float | None, series: list[float], invert: bool = False) -> float:
    if value is None or not series:
        return 0.5
    lo, hi = min(series), max(series)
    if math.isclose(lo, hi):
        base = 0.5
    else:
        base = (value - lo) / (hi - lo)
        base = max(0.0, min(1.0, base))
    return 1 - base if invert else base


def _trend_ratio(current: float | None, base_series: list[float]) -> float:
    if current is None or not base_series:
        return 1.0
    med = median(base_series)
    if med == 0:
        return 1.0
    return current / med


def compute_scores(rows_30d: list[sqlite3.Row]) -> dict[str, Any]:
    cur = latest_row(rows_30d)

    cpc_series = _safe_list(rows_30d, "top_of_search_cpc")
    comp_series = _safe_list(rows_30d, "competitors_count")
    ad_slot_series = _safe_list(rows_30d, "serp_ad_slots")
    rank_series = _safe_list(rows_30d, "organic_rank")

    cpc_n = _minmax_norm(cur["top_of_search_cpc"], cpc_series)
    comp_n = _minmax_norm(cur["competitors_count"], comp_series)
    ad_slot_n = _minmax_norm(cur["serp_ad_slots"], ad_slot_series)
    rank_pressure_n = _minmax_norm(cur["organic_rank"], rank_series)

    competition_score = 100 * (
        0.35 * cpc_n +
        0.30 * comp_n +
        0.20 * ad_slot_n +
        0.15 * rank_pressure_n
    )

    imp_series = _safe_list(rows_30d, "impressions")
    ctr_series = _safe_list(rows_30d, "ctr")
    cvr_series = _safe_list(rows_30d, "cvr")
    orders_series = _safe_list(rows_30d, "orders")

    imp_ratio = _trend_ratio(cur["impressions"], imp_series)
    ctr_ratio = _trend_ratio(cur["ctr"], ctr_series)
    cvr_ratio = _trend_ratio(cur["cvr"], cvr_series)
    orders_ratio = _trend_ratio(cur["orders"], orders_series)

    # 越接近 0 或下降越多，越说明市场被挤压 / 饱和
    demand_weakness = 1 - max(0.0, min(1.5, imp_ratio / 1.2))
    funnel_weakness = 1 - max(0.0, min(1.5, (ctr_ratio * cvr_ratio) / 1.2))
    order_weakness = 1 - max(0.0, min(1.5, orders_ratio / 1.2))

    saturation_score = 100 * (
        0.40 * demand_weakness +
        0.35 * funnel_weakness +
        0.25 * order_weakness
    )
    saturation_score = max(0.0, min(100.0, saturation_score))

    return {
        "date": cur["date"],
        "asin": cur["asin"],
        "competition_score": round(competition_score, 2),
        "saturation_score": round(saturation_score, 2),
        "current_acos": cur["acos"],
        "current_cvr": cur["cvr"],
        "current_ctr": cur["ctr"],
        "signals": {
            "cpc_norm": round(cpc_n, 3),
            "competitor_norm": round(comp_n, 3),
            "ad_slot_norm": round(ad_slot_n, 3),
            "rank_pressure_norm": round(rank_pressure_n, 3),
            "impressions_vs_median": round(imp_ratio, 3),
            "ctr_vs_median": round(ctr_ratio, 3),
            "cvr_vs_median": round(cvr_ratio, 3),
            "orders_vs_median": round(orders_ratio, 3),
        },
    }


def decide_bid_action(score: dict[str, Any], target_acos: float = 0.30) -> dict[str, str]:
    comp = score["competition_score"]
    sat = score["saturation_score"]
    acos = score["current_acos"] if score["current_acos"] is not None else 1.0
    cvr = score["current_cvr"] if score["current_cvr"] is not None else 0.0

    if comp >= 70 and sat >= 65 and acos > target_acos:
        return {
            "action": "不建议提价",
            "reason": "竞争和饱和度都高且 ACOS 超目标，盲目加价大概率放大亏损。",
        }
    if comp >= 65 and cvr >= 0.12 and acos <= target_acos:
        return {
            "action": "小幅提价（+5%~+10%）",
            "reason": "竞争高但转化效率可接受，建议以防守为主的小步提价。",
        }
    if comp < 50 and sat < 45 and acos <= target_acos:
        return {
            "action": "可提价（+10%~+15%）",
            "reason": "竞争/饱和均较低且 ACOS 健康，可争取更多曝光份额。",
        }
    return {
        "action": "维持竞价",
        "reason": "信号分化，建议保持出价并继续观察 1~3 天。",
    }


def _build_metric_from_args(args: argparse.Namespace) -> DailyMetric:
    payload: dict[str, Any] = {
        "date": args.date,
        "asin": args.asin,
        "top_of_search_cpc": args.top_of_search_cpc,
        "competitors_count": args.competitors_count,
        "serp_ad_slots": args.serp_ad_slots,
        "organic_rank": args.organic_rank,
        "impressions": args.impressions,
        "clicks": args.clicks,
        "orders": args.orders,
        "sales": args.sales,
        "ctr": args.ctr,
        "cvr": args.cvr,
        "acos": args.acos,
        "note": args.note,
    }
    return DailyMetric(**payload)


def cmd_init(args: argparse.Namespace) -> None:
    with sqlite3.connect(args.db) as conn:
        ensure_db(conn)
    print(f"数据库已初始化: {args.db}")


def cmd_add(args: argparse.Namespace) -> None:
    with sqlite3.connect(args.db) as conn:
        ensure_db(conn)
        if args.json:
            data = json.loads(Path(args.json).read_text(encoding="utf-8"))
            metric = DailyMetric(**data)
        else:
            metric = _build_metric_from_args(args)
        upsert_metric(conn, metric)
    print(f"已写入: {metric.date} {metric.asin}")


def cmd_report(args: argparse.Namespace) -> None:
    with sqlite3.connect(args.db) as conn:
        ensure_db(conn)
        as_of = args.date or dt.date.today().isoformat()
        rows = fetch_history(conn, args.asin, as_of, args.window_days)
        score = compute_scores(rows)
        rec = decide_bid_action(score, target_acos=args.target_acos)

    print("\n=== Amazon 单品日竞争分析 ===")
    print(f"日期: {score['date']}  ASIN: {score['asin']}")
    print(f"竞争程度指数: {score['competition_score']} / 100")
    print(f"市场饱和度指数: {score['saturation_score']} / 100")
    print(f"建议: {rec['action']}")
    print(f"原因: {rec['reason']}")
    print("\n关键信号:")
    for k, v in score["signals"].items():
        print(f"- {k}: {v}")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Amazon 单品竞争/饱和度追踪工具")
    parser.add_argument("--db", default="amazon_tracker.db", help="SQLite 数据库路径")

    sub = parser.add_subparsers(dest="command", required=True)

    p_init = sub.add_parser("init", help="初始化数据库")
    p_init.set_defaults(func=cmd_init)

    p_add = sub.add_parser("add", help="写入单日数据")
    p_add.add_argument("--json", help="JSON 文件路径（字段名与表结构一致）")
    p_add.add_argument("--date", help="日期 YYYY-MM-DD")
    p_add.add_argument("--asin")
    p_add.add_argument("--top-of-search-cpc", dest="top_of_search_cpc", type=float)
    p_add.add_argument("--competitors-count", dest="competitors_count", type=int)
    p_add.add_argument("--serp-ad-slots", dest="serp_ad_slots", type=int)
    p_add.add_argument("--organic-rank", dest="organic_rank", type=int)
    p_add.add_argument("--impressions", type=int)
    p_add.add_argument("--clicks", type=int)
    p_add.add_argument("--orders", type=int)
    p_add.add_argument("--sales", type=float)
    p_add.add_argument("--ctr", type=float)
    p_add.add_argument("--cvr", type=float)
    p_add.add_argument("--acos", type=float)
    p_add.add_argument("--note")
    p_add.set_defaults(func=cmd_add)

    p_report = sub.add_parser("report", help="输出分析与竞价建议")
    p_report.add_argument("--asin", required=True)
    p_report.add_argument("--date", help="分析日期（默认今天）")
    p_report.add_argument("--window-days", type=int, default=30)
    p_report.add_argument("--target-acos", type=float, default=0.30)
    p_report.set_defaults(func=cmd_report)

    return parser


def main() -> None:
    parser = build_parser()
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
