# Solar City Grid Simulator

A real-time Windows console simulation written in C that models a city power grid powered by solar panels. Place solar panels around city zones, keep them clean and repaired, manage moving cloud cover, and keep the city's power supply above **70%**.

---

## Features

- **Procedural city layout**: 9 non-overlapping zones across a `72 × 40` grid:
  - **4 Residential (`R1`–`R4`)** — `10–40 W` demand each (single-line border)
  - **2 Hospital (`H1`–`H2`)** — `20–50 W` demand each (double-line border)
  - **3 Industrial (`I1`–`I3`)** — `50–200 W` demand each (heavy-line border)
- **Proximity-based power distribution**:
  - Panels directly adjacent to a zone (`distance = 1`) deliver **100%** of their output.
  - Panels `2` cells away deliver **50%** of their output.
  - Panels farther away are disconnected.
  - Shared panels split power proportionally across nearby zones without wasting watts where headroom exists.
- **Weather & dynamic clouds**: Moving clouds sweep across the grid and halve the output of panels underneath them. Cloud aggression is adjustable from level **1** to **5**.
- **Dust buildup & failures**: Active panels accumulate dust over time, reducing output and increasing the chance of random failure.
- **Live ANSI terminal UI**: UTF-8 box-drawing graphics, 256-color status indicators, real-time zone sidebar, failure countdown timer, and cell inspector.
- **Final simulation report**: Displays end reason, ticks/simulated time, installed panels, failure events, cleaning/repair counts, total energy supplied (`Wh`), and final supply percentage.

---

## Requirements

- **OS**: Windows (uses `windows.h` and `conio.h`)
- **Compiler**: GCC / MinGW-w64 (or another Windows C compiler supporting ANSI escape codes and UTF-8 output)
- **Terminal**: At least **120 × 43** characters (the app attempts to resize the console automatically to `125 × 50` and pauses if the window is too small)
- **Font**: A UTF-8/box-drawing capable console font (such as Cascadia Code, Consolas, or Windows Terminal default)

---

## Build & Run

Compile with GCC (MinGW-w64):

```powershell
gcc -Wall -Wextra -O2 solar_city.c -o solar_city.exe
```

Run the simulator:

```powershell
.\solar_city.exe
```

---

## Controls

| Key | Action |
| --- | --- |
| `W` / `A` / `S` / `D` | Move cursor |
| `P` | Place a solar panel at the cursor |
| `X` | Remove a solar panel and return it to inventory |
| `C` | Clean a dusty panel (reset dust to `0%`) |
| `R` | Repair a failed panel (resets dust & failure state) |
| `+` / `-` | Increase / decrease cloud aggression (`1`–`5`) |
| `Enter` | Start the simulation (from setup mode) |
| `Q` | Quit and view the final report |

---

## Simulation Mechanics

| Condition | Panel Output |
| --- | --- |
| Clean (`0–25%` dust) | `12 W` |
| Dusty (`26–50%` dust) | `10 W` |
| Heavily dusty (`51–75%` dust) | `7 W` |
| Very dusty (`76–100%` dust) | `3 W` |
| Failed | `0 W` |
| Under cloud | **50%** of current output |

- **Tick rate**: `250 ms` per simulation tick (`0.25 s` of simulated time)
- **Inventory**: `110%` of the minimum clean panels needed to meet total city demand (capped at `100` panels)
- **Failure condition**: If city-wide supplied power stays below **70%** for **20 consecutive seconds** while running, the simulation ends in failure.

---

## Visual Legend

- **Zones**: Lime = fully supplied, Yellow = shortage
- **Panels (`#`)**: Green (clean) → Yellow (dusty) → Orange (heavy) → Red-orange (very dusty)
- **Grey `#`**: Panel is not connected to any zone
- **Red `X`**: Failed panel (must be repaired with `R`)
- **Cyan `~`**: Cloud cell (panels under clouds show a cyan background)

---

## Project Structure

```text
solar_panel-project/
├── .gitignore       # Ignores build artifacts, binaries, and local IDE configs
├── README.md        # Project documentation
└── solar_city.c     # Main simulation source code
```
