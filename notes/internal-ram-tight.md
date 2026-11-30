---
name: internal-ram-tight
description: Internal RAM is tight (~28 KB free since 2026-11-30, was ~14); new buffers/stacks go to PSRAM, check serial 'm' (DMA free) after changes
metadata:
  node_type: memory
  type: project
  modified: 2026-11-18T10:22:23.090Z
---

Internal RAM on the ESP32-S3 inclinometer is nearly exhausted by the display (strips, bounce buffers, 41 KB display list) and the BT controller. As of 2026-11-18 there were ~15-17 KB free; on 2026-11-24 `m` showed 14 KB internal, 6 KB DMA (serial `m` prints it). Even 8 KB of new static buffers dropped DMA-capable RAM to 0 and made SD writes fail (`esp_dma_capable_malloc ... Not enough heap memory`, `sdmmc_write_blocks failed`).

**Why:** the SDMMC driver needs small DMA-capable internal bounce buffers on every write; the display needs its internal DMA strips.

**How to apply:** put any new buffer >~256 B in PSRAM (`heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`; static .bss is internal and ext-BSS isn't enabled in this framework), create new tasks with `xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)`, and after uploading check `m` on serial for DMA free > ~5 KB. Do the `m` check after a replug/power-cycle: right after `pio -t upload` the reset leaves I2C erroring (touch/expander), which is not a firmware fault. On 2026-11-30 the canvas path scratch (11 KB) and the sine table (4 KB) moved to PSRAM (gfx.cpp `extAlloc`; only touched while a frame is recorded, not per pixel): no fps change (50), `m` went from 13 KB internal / 5 KB DMA to 28 / 20. Each BLE central link costs ~1-4 KB internal while streaming (EcoFlow Delta 2 link: DMA 21 -> 16 KB). The rasterizer edge tables (eX/eY0/eY1/eDx, ~28 KB) and the display list stay internal: they are the per-pixel hot path.

On 2026-11-30 the canvas path scratch (11 KB) and the sine table (4 KB) moved to PSRAM (gfx.cpp `extAlloc`; only touched while a frame is recorded, not per pixel): no fps change (50), `m` went from 13 KB internal / 5 KB DMA to 28 / 20. Each BLE central link costs ~1-4 KB internal while streaming (EcoFlow Delta 2 link: DMA 21 -> 16 KB). The rasterizer edge tables (eX/eY0/eY1/eDx, ~28 KB) and the display list stay internal: they are the per-pixel hot path.

Related: [[panel-odd-rows-damage]] [[ecoflow-delta2-ble]] [[ecoflow-delta2-ble]]
