# BloodCraft in the browser

From the workspace root, build the module next to the HTML shell and serve the directory over HTTP.

```sh
python3 -m http.server 8080 --bind 127.0.0.1 --directory web
```

Open [localhost:8080](http://127.0.0.1:8080/). The generated WASM file is ignored by Git. The browser runs the engine locally and keeps documents in memory until you reload or close the page. STL and STEP download the active document.

Use **+** for a blank document. Enter a command ID followed by a JSON object, or choose a modeling tool to prefill a command and edit its arguments before pressing Enter.

```text
solid.box {"name":"Plate","length":60,"width":40,"height":8}
solid.hole {"body":"Plate","diameter":12}
view.top
```

Click a body to inspect it. Click its eye to toggle visibility. History entries show a feature's fields in **View reply** and prepare an edit for the first available expression.

| Control | Action |
| --- | --- |
| Drag / Shift-drag / wheel | Orbit / pan / zoom |
| Click cube face | Orient the view |
| F / 0 / 1 / 2 / 3 | Fit / isometric / front / top / right |
| B / I / G / W | Toggle browser / inspector / grid / wireframe |
| `/` or Escape | Focus commands / dismiss commands or clear selection |
| Ctrl/Cmd + Z or Ctrl/Cmd + Shift + Z | Undo / redo |

## Host interface

Pass the opaque BigInt from `bc_web_init()` to each call and release it with `bc_web_close`. The shell calls `bc_web_demo` once to load the example into a fresh session. All slice parameters are pointer and byte length pairs. The command ID and JSON arguments use separate UTF-8 slices.

`bc_web_render` produces top-down RGBA8. `bc_web_copy_fb` reads that frame independently of command replies. Execution, measurements, UI snapshots and exports each return a byte count for `bc_web_copy_out`. Read the bytes before requesting another output. Zero indicates failure or no data. A short destination leaves the buffer untouched. Refresh JavaScript memory views after WASM calls that may grow memory.
