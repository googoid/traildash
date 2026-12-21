# CLAUDE.md

TrailDash car dash display firmware (ESP32-S3, PlatformIO), remote IMU firmware (`remote/`, XIAO ESP32-C6, own
PlatformIO project; protocol in `shared/imu_link.h`), iOS GPS link app (`ios/`), enclosure CAD (`enclosure/`).
See README.md for build, usage and architecture.

## Git — always use it

Follow the "Development — use git" section in README.md:

- Start by checking `git status` and `git log --oneline`.
- Commit a working state before risky changes; commit each finished change separately, message says *why*.
- No ad-hoc backup copies — revert with git (`git restore`, `git revert`).
- Commit only when the user asks. Never include co-author attribution in commit messages.

## Project notes

`notes/` holds what earlier sessions learned (hardware quirks, the car's OBD data, workflow preferences),
indexed in `notes/MEMORY.md`. Read the relevant note before working in that area. New notes go there too,
one fact per file. The repo is public, so keep them free of personal data.

## Device

- Build: `~/.platformio/penv/bin/pio run`. Upload (`-t upload`) only when the user says the device is connected.
- Filter tuning lives in `src/config.h` (`TILT_*`); the filter is `src/tilt.cpp`.
- A new setting is one row in the table in `src/settings.cpp` (plus its member in `src/settings.h`, and its
  key in `ios/TrailDashLink/DeviceConfig.swift` if the app shows it). Text settings are read through
  `settings::snapshot()`, never from `cfg` directly.
- The sensor task (`src/main.cpp`) must not print or block: leave messages for the console task (`src/app.h`).
- After changes run `tools/test/run.sh` and `tools/preview/check.sh` (README, "Checks").

## Enclosure CAD

- Run CAD, render and mesh-check scripts with `enclosure/.venv/bin/python` (CadQuery, matplotlib, trimesh,
  manifold3d, scipy...). Don't use `uv run --with ...` or install tools elsewhere. If `.venv` is missing or
  needs another package, see "Enclosure CAD tools" in README.md.

## graphify

This project has a knowledge graph at graphify-out/ with god nodes, community structure, and cross-file relationships.

Rules:
- When graphify-out/graph.json exists, use the graph before your first grep, search or source-file read for a codebase question, and put this rule in every subagent prompt that explores code. For a precise structural lookup, run a terse `file:line` command — `graphify def NAME`, `graphify callers NAME` / `graphify callees NAME` (add `--depth 3` for callers of callers), `graphify chain FROM TO`, `graphify importers FILE`, `graphify tests NAME`, or `graphify outline FILE`; `callers` already cross-checks with rg, so do not grep again to confirm. Use `graphify query "<question>"` for a broad question about how a feature spans files. Read raw files only for the lines these commands point to. Use `graphify path "<A>" "<B>"` for relationships and `graphify explain "<concept>"` for focused concepts. When the answer is under a Markdown heading, `graphify section "<heading>"` prints that section's text, so the .md need not be opened. These return a scoped subgraph, usually much smaller than GRAPH_REPORT.md or raw grep output.
- If graphify-out/wiki/index.md exists, use it for broad navigation instead of raw source browsing.
- Read graphify-out/GRAPH_REPORT.md only for broad architecture review or when query/path/explain do not surface enough context.
- After modifying code, run `graphify update .` to keep the graph current (AST-only, no API cost).
- A committed graphify-out/graph.json is rewritten whole on every build, so a large diff to it in a pull request is expected. Do not flag it as churn or suggest skipping the graph rebuild or its hooks.
