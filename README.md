# BloodCraft

**A full, clean-room parametric 3D CAD engine, desktop IDE, CLI, MCP server, and WebAssembly browser app — written in pure [Blood](https://github.com/anomalyco/blood).**

BloodCraft targets complete functional parity with [SolidCraft](https://github.com/tangency-labs/solidcraft) while running **2×–300× faster**, using **up to 10.8× less RAM**, shipping **28×–33× smaller binaries**, and sporting a signature **crimson & oxblood** CAD interface across desktop, viewport, and web.

![BloodCraft Desktop IDE — Dark Crimson Theme](docs/screenshots/desktop-dark.png)

> **Launch Promo Film (Defense Labs, 1080p60):** [docs/bloodcraft_defense_labs_promo.mp4](docs/bloodcraft_defense_labs_promo.mp4)

<details>
<summary>Light Theme &amp; Browser WASM Screenshots</summary>

### Desktop IDE — Warm Parchment & Crimson Light Theme
![BloodCraft Desktop IDE — Light Crimson Theme](docs/screenshots/desktop-light.png)

### Browser Web App — 6.0 MB Zero-Import WebAssembly (`web/bloodcraft.wasm`)
![BloodCraft Web CAD App](docs/screenshots/web-dark.png)

</details>

---

## Head-to-Head Benchmarks vs SolidCraft

Measured on the same Linux x86_64 workstation against SolidCraft `v0.71.0` (`solidcraft.AppImage` / `solidcraft-cli`) running identical inputs, commands, and a shared 11-step parametric flange mount (`bench_flange.json`: 3 driving parameters, box base, cylindrical hub, boolean join, central bore, and 4 mounting holes). Median wall-clock time across 3–5 runs; peak memory measured via Linux kernel `ru_maxrss`; all runs exited `0`.

### Footprint

| Artifact | SolidCraft (Rust) | BloodCraft (Blood) | Ratio |
| --- | ---: | ---: | ---: |
| Desktop binary | 200 MB (`AppImage`) | **6.1 MB** (`bloodcraft`) | **32.8× slimmer** |
| CLI + MCP server binary | 200 MB (`AppImage`) | **7.1 MB** (`bloodcraft-cli`) | **28.2× slimmer** |
| Browser WASM module | — | **6.0 MB** (`bloodcraft.wasm`, 0 host imports) | Runs 100% locally |
| Source codebase | ~6.48M LOC (~95 crates) | **90.9K LOC** (26 packages) | **~71× slimmer** |

### Latency & Peak Memory

| Workload | SolidCraft | BloodCraft | Speedup | SolidCraft RSS | BloodCraft RSS | Memory Saved |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `--help` (cold start) | 50.1 ms | **1.0 ms** | **52.7×** | 18.6 MiB | **14.7 MiB** | 1.3× |
| `commands` (1,223 JSON) | 167.5 ms | **2.8 ms** | **58.8×** | 40.9 MiB | **14.7 MiB** | **2.8×** |
| `commands --schemas` | 417.9 ms | **3.5 ms** | **120.6×** | 144.8 MiB | **14.7 MiB** | **9.8×** |
| `exec solid.box` | 277.7 ms | **0.9 ms** | **307.0×** | 65.6 MiB | **14.7 MiB** | **4.5×** |
| `eval flange.json` | 505.5 ms | **226.5 ms** | **2.2×** | 102.1 MiB | **29.0 MiB** | **3.5×** |
| `run flange + STL + STEP` | 601.2 ms | **228.7 ms** | **2.6×** | 113.0 MiB | **29.0 MiB** | **3.9×** |
| `snapshot 640×480 PNG` | 999.6 ms | **246.4 ms** | **4.1×** | 312.7 MiB | **29.0 MiB** | **10.8×** |
| `render 160×120 4spp` (path trace) | 680.1 ms | **327.7 ms** | **2.1×** | 296.6 MiB | **29.1 MiB** | **10.2×** |
| `mcp --headless` (4-step JSON-RPC) | 157.4 ms | **1.4 ms** | **109.3×** | 38.8 MiB | **14.7 MiB** | **2.6×** |

### Geometric Parity Verification (`bench_flange.json`)

| Metric | SolidCraft | BloodCraft | Match |
| --- | --- | --- | --- |
| Bounding box (mm) | `[-48, -32, 0]` to `[48, 32, 32]` | `[-48, -32, 0]` to `[48, 32, 32]` | Exact (`0.000 mm`) |
| B-Rep faces | 13 | 13 (`is_watertight: true`) | Exact |
| Surface area (mm²) | 20,985.79 | 20,985.48 | 0.0015% |
| Volume (mm³) | 81,118.94 | 81,062.79 | 0.069% |

### In-Process Kernel Suite (`./bloodcraft-bench`)

| Workload | Per Iteration | Verified |
| --- | ---: | :---: |
| `sketch_lm_qr_solve` (2D constraints → DOF 0) | **0.013 ms** | PASS |
| `drawing_hlr_svg_pdf` (4-view HLR + dims + SVG + PDF) | **0.222 ms** | PASS |
| `ts_script_and_wasm_plugin` (TS CAD script + WASM VM) | **0.275 ms** | PASS |
| `bsp_boolean_subtract` (Box − Cylinder + interference) | **1.687 ms** | PASS |
| `mesh_exports_all` (STL + OBJ + 3MF + GLB + OpenUSD) | **1.964 ms** | PASS |
| `step_ap214_roundtrip` (STEP AP214 write + parse) | **2.047 ms** | PASS |
| `headless_pbr_screenshot` (640×480 PBR + PNG encode) | **16.845 ms** | PASS |
| `bvh_pathtrace_render` (160×120 4-spp GGX + ACES) | **33.484 ms** | PASS |
| `catalog_fuzzy_search` (100 queries × 1,223 commands) | **50.708 ms** | PASS |
| `parametric_box_rebuild` (box + 4 fillets + shell + 4 M5 holes + rebuild) | **837.052 ms** | PASS |

---

## Feature Parity Matrix

- **Exact B-Rep & NURBS Kernel (`bc_brep`, `bc_geom`, `bc_math`):** Analytic & rational NURBS 2D/3D curves and surfaces, Shewchuk exact predicates, 9 solid primitives, extrude/revolve/sweep/loft/surface modeling, zero-clone flat-arena BSP booleans (`Union`/`Subtract`/`Intersect`/`Split`), T-junction healing, interference & minimum clearance, chamfer, rolling-ball fillet, shell, draft, offset, standard holes, circular/rectangular/mirror patterns, Catmull-Clark SubD forms, wall thickness, draft & curvature analysis, section cuts, and exact mass/inertia properties.
- **2D/3D Parametric Sketch Solver (`bc_sketch`, `bc_expr`):** Entities, constraints, analytic-Jacobian Levenberg-Marquardt solver, QR-rank DOF analyzer, expression-driven re-solve, constrained dragging, trim/extend/offset/fillet/chamfer modify ops, and nested profile loop extraction.
- **Specialty Engineering Workspaces (`bc_features`, `bc_standards`, `bc_assembly`, `bc_drawing`, `bc_cam`):**
  - **Sheet Metal:** Base/edge flanges, bends, hems, jogs, reliefs, K-factor/bend-allowance/DIN-6935 rules, flat-pattern unbending & DXF export.
  - **Plastic & Weldments:** Bosses, snap-fits, lip/groove, vents, ribs, rests; 420 structural profiles, miters, copes, gussets, end-caps, weld beads, cut lists.
  - **Mechanical Library:** 59 thread standards (ISO/UNC/UNF/NPT), involute spur gears, splines, keyways, pulleys, ISO fasteners & bearings, tube routing.
  - **Assemblies & Dynamics:** Components, occurrences, all 7 joint types + limits, 5 motion links, rigid groups, RK4 multibody dynamics + springs, SAT/BVH contact detection, exploded views, BOM CSV/JSON, Grübler-Kutzbach mobility.
  - **2D Technical Drawings:** ISO/ANSI sheets, 3D-to-2D HLR + partial-occlusion views, hatched section views, auto 4-view layout, dimensions/GD&T/balloons/tables, `drawing.check`, vector SVG 1.1, multi-page PDF 1.4, and DXF R12 export.
  - **CAM & Additive:** Facing/contour/pocket/drilling toolpaths, GRBL/Fanuc/LinuxCNC/Marlin G-code post-processor, TPMS & strut lattices, 3D-print DFM checks.
- **25+ File Formats (`bc_io_cad`, `bc_io_mesh`, `bc_doc`):** STEP AP203/214/242, IGES 5.3, FreeCAD `.FCStd`, Rhino `.3dm`, CADIR exchange snapshots, binary/ASCII STL, OBJ+MTL, PLY, glTF/GLB, OpenUSD `.usda`, 3MF (pure-Blood ZIP), VRML, DXF, SVG, PDF, Airfoil `.dat`, Excellon, Gerber, KiCad PCB, XYZ/PCD point clouds (voxel downsample + RANSAC/PCA fitting), URDF, MJCF, SprutCAM OSD, native `.bcx`/JSON, and Git `textconv`.
- **Rendering & Visualization (`bc_render`, `bc_color`):** Z-up camera, pure-Blood lossless PNG encoder, Z-buffered PBR/Edges/Wireframe/X-Ray/Zebra/Draft/Curvature/Section-Cut viewport rasterizer, deterministic BVH Monte Carlo GGX path tracer with ACES/Reinhard tone mapping, 37 engineering materials, 26 appearance presets, and BloodCraft crimson Dark & Light themes.
- **1,223 Commands, 42 MCP Tools, Scripting & WASM Plugins (`bc_catalog`, `bc_engine`, `bc_mcp`, `bc_mcp_proto`, `bc_script`, `bc_plugin`):**
  - Complete 1,223-command catalog with JSON Schemas, fuzzy search, and 6 built-in modeling skill guides.
  - Full MCP JSON-RPC 2.0 server (bounded stdio + Bearer-authenticated Streamable HTTP), Resources, Prompts, Conjure closed visual-numeric loop, and all 42 tools (11 default core tools + `--all-tools`).
  - Built-in TypeScript-subset CAD scripting engine with `{expect}` assertions.
  - Pure-Blood WebAssembly 1.0 MVP binary decoder & fuel/memory-metered sandbox VM for plugins (`net` permission always refused).
- **Three Delivery Targets:**
  - **Desktop CAD IDE (`apps/bloodcraft`):** Pure-Blood `bc_ui_kit` + minimal C11 X11 bridge (only `-lX11`), full ribbon/browser/inspector/parameters/assistant/timeline/command-palette/ViewCube UI and headless PNG rendering.
  - **Full CLI + MCP Server (`apps/bloodcraft_cli`):** All 17 subcommand groups (`run`, `eval`/`inspect`, `exec`, `commands`, `skill`, `snapshot`, `render`, `check`, `script`, `textconv`, `export-snapshot`, `mcp`, `plugin`, `bench-agent`, `licences`, `version`, `help`).
  - **WebAssembly Browser App (`apps/bloodcraft_web` + `web/`):** 6.0 MB zero-host-import `bloodcraft.wasm` driving an interactive crimson HTML5 canvas IDE with live STL/STEP download.

---

## Workspace Architecture (26 Packages)

```text
BloodCraft/
├── pkg/
│   ├── bc_math        Linear algebra, Shewchuk predicates, roots, LU/Cholesky/QR/CG, Jacobi
│   ├── bc_color       Crimson Dark/Light CadTheme, 37 materials, 26 appearances, display units
│   ├── bc_expr        Parametric expression parser/evaluator, dimensional units, DAG ParamTable
│   ├── bc_catalog     All 1,223 SolidCraft-compatible commands, JSON schemas, fuzzy search, skills
│   ├── bc_plugin      Pure-Blood WASM 1.0 MVP decoder, metered stack VM, manifest/permission guard
│   ├── bc_script      TypeScript-subset CAD scripting interpreter with closures & {expect} checks
│   ├── bc_mcp_proto   JSON-RPC 2.0 framing, base64, O(1)-memory stdio, Bearer HTTP/1.1 parser
│   ├── bc_cam         CNC toolpaths, GRBL/Fanuc/LinuxCNC/Marlin G-code, TPMS/strut lattices, DFM
│   ├── bc_standards   59 thread tables, 420 structural profiles, gears/splines/fasteners/sheet rules
│   ├── bc_geom        NURBS 2D/3D curves & surfaces, SSI, hole triangulation, SAH BVH, exact inertia
│   ├── bc_render      PBR/edge/analysis rasterizer, lossless PNG encoder, BVH Monte Carlo path tracer
│   ├── bc_assembly    Components, 7 joints, motion links, RK4 dynamics, SAT/BVH contacts, BOM
│   ├── bc_drawing     3D-to-2D HLR, sections/hatching, dims/GD&T, drawing.check, SVG/PDF/DXF
│   ├── bc_sketch      2D/3D sketches, Levenberg-Marquardt + QR DOF solver, loop extraction
│   ├── bc_io_mesh     Pure-Blood ZIP + STL, OBJ, PLY, glTF/GLB, USD, 3MF, VRML, DXF, SVG, PCB, URDF
│   ├── bc_brep        Exact B-Rep kernel, zero-clone BSP booleans, fillet/chamfer/shell/SubD/HLR
│   ├── bc_features    Sheet metal + flat pattern, plastic, weldments, gears/fasteners, mesh-to-BRep
│   ├── bc_io_cad      STEP AP203/214/242, IGES 5.3, FreeCAD .FCStd, Rhino .3dm, CADIR snapshots
│   ├── bc_doc         Parametric timeline, rollback/suppress/reorder, undo/redo, checkpoints, textconv
│   ├── bc_ui_kit      Pure-Blood CAD IDE toolkit, bitmap font, ViewCube, adaptive panels & hit-testing
│   ├── bc_engine      Multi-tab session dispatching all 1,223 commands, scripting, render & I/O
│   └── bc_mcp         42 MCP tools, resources, prompts, Conjure loop, stdio & Streamable HTTP server
├── apps/
│   ├── bloodcraft     Native Linux X11 + headless crimson CAD IDE (6.1 MB)
│   ├── bloodcraft_cli Full CLI + MCP server binary (7.1 MB)
│   └── bloodcraft_web Zero-import WebAssembly browser CAD engine (6.0 MB)
├── bench/
│   └── bloodcraft_bench 10-workload kernel & end-to-end CAD benchmark harness (6.5 MB)
└── web/               Crimson HTML5/Canvas browser shell for bloodcraft.wasm
```

---

## Quickstart

Requires the [Blood toolchain](https://github.com/anomalyco/blood) (`blood 0.0.22+`; for native Linux desktop GUI, `libx11-dev` / Xlib headers; for WASM builds, `wasm-ld`).

### Load, Test, Check & Lint the Entire Workspace

```sh
blood load .
blood test          # 413 tests across all 26 packages
blood check         # 0 errors
blood lint
```

### Build & Run the Desktop CAD IDE

```sh
# Build and install into ~/.local/bin and your Linux app launcher menu (Wayland + X11)
./install.sh

# Or build directly
blood build bloodcraft.main --release --opt 3 --lto thin -o ./bloodcraft

# Launch interactive native Wayland/X11 CAD window (~20.2 ms cold launch on Hyprland)
bloodcraft --demo

# Or render a headless 1280x720 screenshot (dark or light theme)
bloodcraft --demo --theme dark --headless-render shot-dark.png --width 1280 --height 720
bloodcraft --demo --theme light --headless-render shot-light.png --width 1280 --height 720
```

### Build & Run the CLI and MCP Server

```sh
blood build bloodcraft_cli.main --release --opt 3 --lto thin -o ./bloodcraft-cli

# Inspect all 1,223 commands with JSON schemas
./bloodcraft-cli commands --schemas | head -c 400

# Run a single CAD command
./bloodcraft-cli exec solid.box '{"length":60,"width":40,"height":20}'

# Evaluate a script and export STEP + STL + 640x480 shaded PNG
./bloodcraft-cli run design.json --out part.step --out part.stl
./bloodcraft-cli snapshot design.json --out preview.png --width 640 --height 480

# Start the stdio MCP server for AI agents (add --conjure for closed-loop visual verification)
./bloodcraft-cli mcp --headless --conjure
```

### Build & Run in the Browser (WebAssembly)

```sh
blood build bloodcraft_web --target wasm32-unknown-unknown --emit cdylib -o web/bloodcraft.wasm
python3 -m http.server 8080 --bind 127.0.0.1 --directory web
# Open http://127.0.0.1:8080/
```

### Run the Benchmark Suite

```sh
blood build bloodcraft_bench.main --release --opt 3 --lto thin -o ./bloodcraft-bench
./bloodcraft-bench
./bloodcraft-bench --json
./bloodcraft-bench --compare-workload
```

---

## License

BloodCraft is licensed under the **MIT License** — see [LICENSE](LICENSE) and [NOTICE](NOTICE).
