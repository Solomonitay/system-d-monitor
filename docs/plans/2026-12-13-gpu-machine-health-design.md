# GPU & Machine Health Dashboard Design

Date: 2026-12-13  
Target hardware: Guition ESP32-S3-4848S040 (480×480, 48×20 character grid) monitoring an NVIDIA DGX Spark (Grace + GB10, 128 GB unified memory) and standard discrete-GPU servers.

---

## 1. Goal

Show GPU and host machine health (GPU temperature, GPU power draw, GPU utilization, GPU memory / unified memory, hottest thermal zone, CPU, RAM, disk, plus optional throttle and stuck-inference indicators) on the SYSTEM-D Monitor dashboard, with warning and critical colours past configurable thresholds.

Health monitoring is **optional per server** in `include/config.h`: leaving `health_host` empty (`nullptr` or `""`, or using the existing 3-field `{name, host, port}` entry) disables it completely—no extra HTTP requests, no Health page in the cycle, and zero visual changes on Overview or Graphs.

---

## 2. Data Source Selection: `nv-monitor`

### Options evaluated

| Source | Verdict | Rationale |
|---|---|---|
| **`nv-monitor`** (`github.com/wentbackward/nv-monitor`) | **Chosen** | Single <80 KB C binary, zero runtime dependencies, built specifically for **DGX Spark (Grace + GB10)**. Exposes a Prometheus/OpenMetrics `/metrics` endpoint (default port `9101`) with optional Bearer token auth (`-t` / `NV_MONITOR_TOKEN`). Covers GPU + CPU + unified RAM (HugePages-aware) + highest thermal zone + ConnectX NIC temp + disk in a single ~4 KB HTTP GET. Reuses our streaming Prometheus line-parser approach. |
| `dcgm-exporter` | Rejected | Weak/unsupported on DGX Spark GB10 (NVIDIA forum reports no plans to support DCGM on Spark; identical telemetry across vGPU devices) and does not expose host CPU/RAM/disk/thermal zones. |
| `node-exporter` (+ cron script) | Rejected | No native GPU metrics; requires maintaining a custom `nvidia-smi` textfile collector script + systemd timer on the host. |
| `agents` bridge (`src/net/agents.*`) | Rejected | Runs on the user's desktop Mac for Orca agent control (`AGENTS_HOST`), not per-GPU-server and not on the DGX Spark. |

### DGX Spark (GB10) telemetry nuances (verified against `nv-monitor.c`)

1. **Unified memory:** On GB10, NVML returns `NVML_ERROR_NOT_SUPPORTED` for `nvmlDeviceGetMemoryInfo`, so `nv-monitor` omits `nv_gpu_memory_total_bytes` / `nv_gpu_memory_used_bytes`. When GPU metrics are present without `nv_gpu_memory_*` and system memory is present, the firmware marks `unified_mem = true`, labels the GPU box `unified`, and surfaces system/unified RAM (`nv_memory_used_bytes` / `nv_memory_total_bytes`, which `nv-monitor` computes with HugePages handling). Discrete GPUs (H100, RTX) export `nv_gpu_memory_*` and show both VRAM and system RAM.
2. **GPU die power vs. wall power:** `nv_gpu_power_watts` reports Blackwell GPU die power (~22–25 W idle, ~30–55 W decode, ~95–120 W stress; GB10 SoC TDP 140 W, wall peak ~200 W), **not** wall power. Always labeled **`GPU W`**.
3. **Thermal hotspots:** GPU temperature alone can miss hot spots—on DGX Spark, CPU/SoC thermal zones can reach ~95 °C while the GPU die reads ~82 °C. `nv-monitor`'s `nv_cpu_temperature_celsius` scans `/sys/class/thermal/thermal_zone0..19/temp` and reports the **hottest thermal zone**. We display it prominently as `Zone` (using the same configurable temp warn/crit thresholds, default 85 °C / 95 °C, since Spark idles warm around ~45 °C) alongside `nv_nic_asic_temperature_celsius` (ConnectX-7 ASIC temp) when exported.
4. **Power as a "stuck" signal:** Utilization alone can mislead—a hung engine on Spark can show ~95% GPU util while GPU power drops to 16–27 W and zero tokens are generated. We compute `HealthView::stuck_hint` when:
   - health is fresh (`ok`),
   - `gpu_util_pct >= HEALTH_STUCK_UTIL_PCT` (default `80%`),
   - `gpu_power_w <= HEALTH_STUCK_POWER_W` (default `30 W`),
   - engine reports `running > 0` and live `tg_live == 0` (no token progress),
   - sustained for `>= HEALTH_STUCK_S` (default `15 s`; `0` disables).
   This boolean (`View::health.stuck_hint`) and duration (`View::health.stuck_s`) are exposed cleanly on `View` so the parallel "Live activity" work can align with or consume the same signal.
5. **Throttle reasons:** Upstream `nv-monitor` does not currently export NVML throttle reasons. To stay future-proof without faking data, the parser recognises `nv_gpu_throttle_reasons` (NVML `clocksThrottleReasons` bitmask, ignoring harmless `GpuIdle` `0x01` and `ApplicationsClocksSetting` `0x02` bits) if exported by a newer build or fork, and displays a `THROTTLE` flag only when exported and active.
6. **Honest zeros:** `nv-monitor` returns `0` for `nv_cpu_temperature_celsius` and `nv_cpu_frequency_mhz` if sysfs is unreadable; our parser treats `<= 0` for temperatures and frequency as absent (`NaN` → `no data`).

### Exact `nv-monitor` metrics parsed

| Metric | Labels matched | Aggregation / Rule |
|---|---|---|
| `nv_gpu_info` | `name` | First GPU name (for box title) |
| `nv_gpu_temperature_celsius` | any `gpu` | max across GPUs; `<= 0` ignored |
| `nv_gpu_power_watts` | any `gpu` | sum across GPUs (`GPU W`) |
| `nv_gpu_utilization_percent` | any `gpu` | max across GPUs |
| `nv_gpu_clock_mhz` | `type="graphics"` | max across GPUs; `<= 0` ignored |
| `nv_gpu_memory_used_bytes` | any `gpu` | sum across GPUs (absent on GB10) |
| `nv_gpu_memory_total_bytes` | any `gpu` | sum across GPUs (absent on GB10) |
| `nv_gpu_fan_speed_percent` | any `gpu` | max across GPUs (absent on Spark) |
| `nv_gpu_temperature_peak_30m_celsius` | any `gpu` | max across GPUs; `<= 0` ignored |
| `nv_gpu_power_peak_30m_watts` | any `gpu` | sum across GPUs |
| `nv_gpu_throttle_reasons` | any `gpu` | bitwise OR across GPUs (optional) |
| `nv_cpu_temperature_celsius` | — | hottest thermal zone; `<= 0` ignored |
| `nv_cpu_temperature_peak_30m_celsius` | — | 30m peak zone temp; `<= 0` ignored |
| `nv_nic_asic_temperature_celsius` | — | ConnectX NIC ASIC temp; `<= 0` ignored |
| `nv_cpu_usage_percent` | `cpu="overall"` | exact label match (per-core ignored) |
| `nv_cpu_frequency_mhz` | — | `<= 0` ignored |
| `nv_load_average` | `interval="1m"` | 1-minute load average |
| `nv_memory_total_bytes` | — | total system / unified RAM |
| `nv_memory_used_bytes` | — | app memory used (HugePages-aware) |
| `nv_memory_bufcache_bytes` | — | kernel buffers + page cache |
| `nv_swap_total_bytes` / `nv_swap_used_bytes` | — | swap (omitted if total == 0) |
| `nv_disk_total_bytes` / `nv_disk_used_bytes` | `mountpoint="/"` | root mount preferred; falls back to first real mount |
| `nv_uptime_seconds` | — | host uptime |

---

## 3. Configuration & Networking

### Per-server config (`include/config.example.h`, `src/app_config.h`)

`ServerCfg` adds three defaulted fields so existing 3-field `{name, host, port}` configs compile untouched:

```cpp
struct ServerCfg {
  const char* name;
  const char* host;
  uint16_t port;
  const char* health_host = nullptr;   // nullptr or "" = health off
  uint16_t health_port = 0;            // 0 defaults to 9101 when health_host is set
  const char* health_token = nullptr;  // optional Bearer token (nv-monitor -t / NV_MONITOR_TOKEN)
};
```

Configurable thresholds (with DGX Spark–tuned defaults, overridable in `config.h`):

- `HEALTH_TEMP_WARN_C 85`, `HEALTH_TEMP_CRIT_C 95`
- `HEALTH_POWER_WARN_W 90`, `HEALTH_POWER_CRIT_W 115` (`0` = disable power colour warning)
- `HEALTH_MEM_WARN_PCT 80`, `HEALTH_MEM_CRIT_PCT 92`
- `HEALTH_CPU_WARN_PCT 85`, `HEALTH_CPU_CRIT_PCT 95`
- `HEALTH_DISK_WARN_PCT 80`, `HEALTH_DISK_CRIT_PCT 90`
- `HEALTH_STUCK_UTIL_PCT 80`, `HEALTH_STUCK_POWER_W 30`, `HEALTH_STUCK_S 15` (`0` = off)

### HTTP & Polling

- `http::get()` gains an optional trailing `const char* bearer = nullptr` parameter; when non-empty it sends `Authorization: Bearer <token>\r\n` (never logged to serial).
- Polled inside the active server's existing poller task on core 0 (zero new FreeRTOS tasks, zero new internal RAM stacks; `HealthPromParser` uses a 512-byte line buffer in its own scope, never overlapping `PromParser`'s 2 KB buffer).
- Failure isolation: a failing or unreachable health endpoint backs off to 10 s after 3 consecutive failures so it never slows down LLM `/metrics` polling or marks the inference server `DOWN`. Conversely, if the inference engine is `DOWN`, the health endpoint is still polled so thermal/OOM state stays visible.

---

## 4. UI Layout (48 × 20 cells) & Readability Choices

### Where health appears

1. **Dedicated `HEALTH` page (`Page::HEALTH`)** in the centre-tap cycle (`Overview → Graphs → Health → [Agents → Keys →] Overview`), **only** when the active server has `health_host` configured. Switching to a server without health drops back to `Overview`.
2. **At-a-glance Overview badge** (only when `health.enabled`): a compact right-hand notch on the `Throughput` box top border (row 4, which otherwise has 33 unused `─` cells):
   - Nominal: `GPU 72°C · 48W · 84%` (coloured `GOOD` / `WARN` / `BAD` by worst active status)
   - Hotspot alert (zone warmer than GPU and `>= warn`): `ZONE 95°C · 48W`
   - Throttle alert: `THROTTLE 88°C` (`STATE_BAD`)
   - Stuck hint: `STUCK? 22W · 95%` (`STATE_BAD`)
   - Unreachable: `GPU offline` (`STATE_WAIT`) or `GPU no data` (`DIM`)
   When `health_host` is empty, nothing is drawn and Overview/Graphs goldens are byte-for-byte unchanged.

### Health page layout sketch (48 × 20 cells)

Matches Overview's exact 4-box rhythm (`BORDER`, `BOX2`, `BOX3`, `BOX4`) on rows 0–3, 4–10, 11–16, 17–19:

```text
╭─┐SYSTEM-D┌─────┐11-02-26 12:47:33 PM┌─┐⣀⣤⣶⣿┌─╮
│ dgx-spark · 192.168.1.50             OK BUSY │
│ TensorFold · deepseek-v4.1-flash-1017        │
╰──────────────────────────────────────────────╯
╭─┐GPU · NVIDIA GB10┌────────────────┐unified┌─╮
│ TEMP  ７２ °C      PWR  ４８．５ GPU W       │
│ GPU                draw                      │
│ Util  84.0% ████████████████░░░░    2100 MHz │
│ Zone  86°C · NIC 54°C                        │
│ 30m   pk 84°C · 92.4 GPU W · zone 91°C       │
╰──────────────────────────────────────────────╯
╭─┐Machine┌──────────────────────────┐up 4d12h┌╮
│ CPU   34.5% ████████░░░░░░░░░░░    load 4.12 │
│ RAM   94.2G/128G  73.6% ███████████░░░░░░░░░ │
│       cache 18.4G · swap 0.0/8.0G · 3.9 GHz  │
│ Disk  612G/953G   64.2% ██████████░░░░░░░░░░ │
╰──────────────────────────────────────────────╯
╭─┐Status┌─────────────────────────────────────╮
│ WARN: Zone 86°C (warn 85°C · crit 95°C)      │
╰─┘≡└─┘poll 2s · ok 0.4s ago└──┘tap: overview└─╯
```

*(Fullwidth digits `７２` and `４８．５` mark the 2× hero cells, 20×40 px each. On discrete GPUs, row 9 shows `VRAM  18.4G/24.0G  76.7% ███████████░░░░░` instead of 30m peaks.)*

### Readability choices

- **2× hero numbers** for the two primary glanceable health metrics: GPU Temperature (`°C`, adding U+00B0 `°` to Terminus via `tools/font/mkfont.py`) and GPU Power (`GPU W`).
- **Clear status colours** from the active btop theme (`GOOD` / `WARN` / `BAD`) on every thresholded metric and bar, plus fixed theme-independent alert colours (`STATE_OK` green, `STATE_WAIT` orange, `STATE_BAD` red) on the `Status` line and alarm badges so a thermal or stuck alert stands out in every one of the 42 themes.
- **Nothing cramped:** 44 content columns per row, dynamic-width bars on RAM/Disk/VRAM (shrinking cleanly on worst-case `128G/128G 100.0%`), generous horizontal spacing between the two hero numbers, and honest `no data` for any unavailable field.

---

## 5. Host Setup (DGX Spark)

```sh
# Build nv-monitor (or download the aarch64 release binary from GitHub)
git clone https://github.com/wentbackward/nv-monitor.git
cd nv-monitor && make && sudo make install

# Run headless on port 9101 with a Bearer token (systemd service recommended)
NV_MONITOR_TOKEN="choose-a-token" nv-monitor -n -p 9101

# Verify from another machine on the LAN
curl -s -H "Authorization: Bearer choose-a-token" http://dgx-spark.lan:9101/metrics | head -n 20
```

Then add the health fields to the server entry in `include/config.h`:

```cpp
#define SERVERS { \
    {"dgx-spark", "dgx-spark.lan", 40000, "dgx-spark.lan", 9101, "choose-a-token"}, \
}
```
