---
name: Review finding
about: 记录设计/代码/真实性审阅发现的问题（抽象到 review 类别，遵循 docs/REVIEW_ARCHITECTURE.md）
title: "[review] "
labels: review
assignees: ''
---

## 审阅类别

<!-- 从 docs/REVIEW_ARCHITECTURE.md 选择：causality / world / memory / concurrency / control / numeric / isolation / ci / manual-fidelity -->

- 类别：
- 关联规则 ID（如 RA-003；无自动规则时写 manual-*）：
- 严重程度（P0 / P1 / P2）：
- 锁定提交 / 分支：

## 问题描述

<!-- 说明违背了哪条不变量或需求；区分事实、推导与假设。 -->

## 证据

- 源码位置 / ADR / 需求条目 / 命令输出（请移除本机路径、用户名、个人信息与凭据）：
- 复现命令或最小场景（若已执行）：

## 影响

<!-- 会影响哪些模块：物理/虚拟世界、观测、算法边界、指令、工作台、CI 等。 -->

## 建议处理

<!-- 修复方案、需要补充的不变量测试锚点（RA-010）、是否需要 ADR/报告更新；
     若采用受控豁免，写明 // fogre-review: allow <rule-id>: <reason> 与后果处理。 -->

## 验证计划

| 检查 | 命令 | 预期结果 |
|---|---|---|
| Review architecture gate | `uv run --no-sync python tools/review/check_review_rules.py` | PASS / REVIEWED |
| 相关 CTest | | |
| Sanitizer / 人工验证 | | |
