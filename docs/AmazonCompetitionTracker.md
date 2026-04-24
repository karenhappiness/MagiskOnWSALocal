# Amazon 单品竞争程度 / 市场饱和度日追踪工具

> 脚本路径：`scripts/amazon_competition_tracker.py`

这个工具用于**每天记录单个 ASIN 的关键投放指标**，并自动生成：
- 竞争程度指数（0~100）
- 市场饱和度指数（0~100）
- 当日竞价动作建议（提价/维持/不提价）

适合用于辅助判断：**今天要不要提高广告竞价**。

---

## 1. 初始化

```bash
python3 scripts/amazon_competition_tracker.py --db data/amazon_tracker.db init
```

---

## 2. 每日写入数据

### 方式 A：命令行参数

```bash
python3 scripts/amazon_competition_tracker.py --db data/amazon_tracker.db add \
  --date 2026-04-24 \
  --asin B0XXXXXXX \
  --top-of-search-cpc 1.25 \
  --competitors-count 42 \
  --serp-ad-slots 12 \
  --organic-rank 18 \
  --impressions 22000 \
  --clicks 540 \
  --orders 62 \
  --sales 1860 \
  --ctr 0.0245 \
  --cvr 0.1148 \
  --acos 0.27 \
  --note "Prime Day 前预热"
```

### 方式 B：JSON 导入

`daily.json` 示例：

```json
{
  "date": "2026-04-24",
  "asin": "B0XXXXXXX",
  "top_of_search_cpc": 1.25,
  "competitors_count": 42,
  "serp_ad_slots": 12,
  "organic_rank": 18,
  "impressions": 22000,
  "clicks": 540,
  "orders": 62,
  "sales": 1860,
  "ctr": 0.0245,
  "cvr": 0.1148,
  "acos": 0.27,
  "note": "Prime Day 前预热"
}
```

导入：

```bash
python3 scripts/amazon_competition_tracker.py --db data/amazon_tracker.db add --json daily.json
```

---

## 3. 生成分析报告（含是否提价建议）

```bash
python3 scripts/amazon_competition_tracker.py --db data/amazon_tracker.db report \
  --asin B0XXXXXXX \
  --window-days 30 \
  --target-acos 0.30
```

输出示例：
- 竞争程度指数: 72.3 / 100
- 市场饱和度指数: 68.9 / 100
- 建议: 不建议提价

---

## 4. 指标含义（简版）

### 竞争程度指数
综合以下压力信号：
- Top of Search CPC
- 竞品数量（competitors_count）
- 搜索页广告位拥挤程度（serp_ad_slots）
- 自然位排名压力（organic_rank）

分数越高，说明当日竞价环境越“卷”。

### 市场饱和度指数
综合以下“需求疲态”信号：
- 曝光相对 30 天中位数是否下滑
- CTR × CVR 漏斗效率是否下滑
- 订单相对 30 天中位数是否下滑

分数越高，说明市场更接近饱和/挤压。

---

## 5. 建议接入方式

- 每天固定时间（例如 UTC 01:00）将广告报表聚合后写入本工具。
- 连续至少 14~30 天数据后，建议会明显稳定。
- 如果你有更细的维度（关键词级、placement 级），可在脚本中扩展字段后再打分。

---

## 6. 自动化（Linux Cron 示例）

```bash
0 1 * * * /usr/bin/python3 /path/to/repo/scripts/amazon_competition_tracker.py --db /path/to/repo/data/amazon_tracker.db add --json /path/to/daily.json
10 1 * * * /usr/bin/python3 /path/to/repo/scripts/amazon_competition_tracker.py --db /path/to/repo/data/amazon_tracker.db report --asin B0XXXXXXX --window-days 30 --target-acos 0.30 > /path/to/report.txt
```

