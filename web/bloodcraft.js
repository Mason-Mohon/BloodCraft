// Blood owns the session. All pointers below refer to temporary, caller-owned buffers.
async function openSession() {
  const response = await fetch(new URL("bloodcraft.wasm", import.meta.url))
  if (!response.ok) throw Error("Could not load bloodcraft.wasm (HTTP " + response.status + ")")
  const { instance } = await WebAssembly.instantiate(await response.arrayBuffer(), {})
  const e = instance.exports
  e.__wasm_call_ctors?.()
  const h = e.bc_web_init()
  if (!h || !e.bc_web_demo(h)) throw Error("Could not start the demo session")
  const encoder = new TextEncoder(), decoder = new TextDecoder()

  function scratch(length, use) {
    if (!length) throw Error("No data returned by BloodCraft")
    const p = e.blood_alloc(length, 16) >>> 0
    if (!p) throw Error("Out of WebAssembly memory")
    try { return use(p) } finally { e.blood_free(p, length) }
  }

  function send(fn, ...strings) {
    const bytes = strings.map(s => encoder.encode(s))
    return scratch(bytes.reduce((n, b) => n + b.length, 0), p => {
      const memory = new Uint8Array(e.memory.buffer)
      const args = []
      for (const b of bytes) {
        memory.set(b, p)
        args.push(p, b.length)
        p += b.length
      }
      return fn(h, ...args)
    })
  }

  // Calls can grow memory. Construct the view after copying and consume it before free.
  function read(n, copy, consume) {
    return scratch(n, p => {
      if (copy(h, p, n) !== n) throw Error("Incomplete WebAssembly output")
      return consume(new Uint8Array(e.memory.buffer, p, n))
    })
  }
  const json = n => read(n, e.bc_web_copy_out, b => JSON.parse(decoder.decode(b)))
  return {
    exec: (cmd, params) => json(send(e.bc_web_exec, cmd, JSON.stringify(params))),
    measure: () => json(e.bc_web_measure_len(h)),
    ui: () => json(e.bc_web_ui_len(h)),
    key: key => send(e.bc_web_key, key),
    down: (x, y, pan) => e.bc_web_mouse_down(h, x, y, pan),
    move: (x, y) => e.bc_web_mouse_move(h, x, y),
    up: (x, y) => e.bc_web_mouse_up(h, x, y),
    wheel: dy => e.bc_web_wheel(h, dy),
    close: () => e.bc_web_close(h),
    file(format) {
      const n = format === "stl" ? e.bc_web_export_stl(h) : e.bc_web_export_step(h)
      return read(n, e.bc_web_copy_out, b => new Blob([b], { type: "model/" + format }))
    },
    render(ctx, width, height) {
      const n = e.bc_web_render(h, width, height)
      if (n !== 4 * width * height || n !== e.bc_web_fb_len(h)) throw Error("Invalid viewport size")
      read(n, e.bc_web_copy_fb, b => {
        const pixels = new Uint8ClampedArray(b.buffer, b.byteOffset, n)
        ctx.putImageData(new ImageData(pixels, width, height), 0, 0)
      })
    }
  }
}

const $ = selector => document.querySelector(selector)
const all = selector => document.querySelectorAll(selector)
const compact = matchMedia("(max-width: 820px)")
const canvas = $("canvas"), ctx = canvas.getContext("2d", { alpha: false })
const input = $("#input"), palette = $("#palette")
const icons = {
  box: "M12 2 22 7.5V17L12 22 2 17V7.5Zm0 20V12L2 7.5M12 12l10-4.5",
  wire: "M12 2 22 7.5V17L12 22 2 17V7.5Zm0 20V2M2 7.5 22 17M22 7.5 2 17",
  cylinder: "M4 6a8 3.5 0 1 0 16 0A8 3.5 0 1 0 4 6v12a8 3.5 0 1 0 16 0V6",
  sphere: "M2 12a10 10 0 1 0 20 0 10 10 0 1 0-20 0m0 0a10 4 0 1 0 20 0M12 2a4 10 0 0 0 0 20",
  hole: "M2 9 12 4l10 5-10 5ZM2 9v6l10 5 10-5V9M9 9a3 1.5 0 1 0 6 0 3 1.5 0 1 0-6 0",
  plus: "M12 5v14M5 12h14", download: "M12 3v12m-5-5 5 5 5-5M4 15v5h16v-5",
  undo: "M9 5 3 11l6 6M3 11h11q7 0 7 8", redo: "M15 5l6 6-6 6m6-6H10q-7 0-7 8",
  left: "M3 4h18v16H3zM9 4v16", right: "M3 4h18v16H3zM15 4v16",
  grid: "M3 3h18v18H3zM9 3v18m6-18v18M3 9h18M3 15h18",
  fit: "M3 9V3h6m6 0h6v6M3 15v6h6m6 0h6v-6M8 8h8v8H8z",
  terminal: "m4 6 6 6-6 6m9-1h7", enter: "M20 5v10H4m5-5-5 5 5 5",
  eye: "M2 12q10-15 20 0-10 15-20 0M9 12a3 3 0 1 0 6 0 3 3 0 1 0-6 0",
  hidden: "M3 3l18 18M2 12q3-5 5-5m4-2q6-1 11 7l-3 4M2 12q6 10 14 6"
}
function icon(name) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg")
  const path = document.createElementNS(svg.namespaceURI, "path")
  svg.setAttribute("viewBox", "0 0 24 24")
  svg.setAttribute("aria-hidden", "true")
  path.setAttribute("d", icons[name] || icons.box)
  svg.append(path)
  return svg
}
for (const el of all("[data-icon]")) {
  if (!el.textContent.trim() && el.title) el.setAttribute("aria-label", el.title)
  el.prepend(icon(el.dataset.icon))
}

function status(message, error = false) {
  const el = $("#status")
  el.textContent = el.title = message
  el.classList.toggle("error", error)
}
function report(error) {
  status(error.message || String(error), true)
  console.error(error)
}
window.addEventListener("error", event => report(event.error || event.message))
let cad, ui, measures, scheduled = false
function redraw() {
  if (scheduled) return
  scheduled = true
  requestAnimationFrame(() => {
    scheduled = false
    const { clientWidth: w, clientHeight: h } = canvas
    if (!w || !h) return
    // Bound software rasterization cost even on ultra-wide and high-DPI screens.
    const scale = Math.min(devicePixelRatio, Math.sqrt(1600000 / (w * h)), 8192 / Math.max(w, h))
    const width = Math.max(1, Math.round(w * scale)), height = Math.max(1, Math.round(h * scale))
    if (canvas.width !== width || canvas.height !== height) {
      canvas.width = width
      canvas.height = height
    }
    cad.render(ctx, width, height)
  })
}

function treeButton(name, glyph, title, action) {
  const button = document.createElement("button")
  button.append(icon(glyph))
  if (name) {
    const label = document.createElement("span")
    label.textContent = name
    button.append(label)
  }
  button.title = title
  button.setAttribute("aria-label", title)
  button.onclick = action
  return button
}

function showTree() {
  $("#count").textContent = measures.body_count
  $("#steps").textContent = ui.features.length
  $("#bodies").replaceChildren(...measures.bodies.map(({ name }) => {
    const row = document.createElement("div")
    const hidden = ui.hidden.includes(name), selected = ui.selected.includes(name)
    row.className = "row" + (selected ? " selected" : "") + (hidden ? " hidden" : "")
    row.append(
      treeButton(name, "box", name, () => run(selected ? "select.clear" : "select.set", { bodies: [name] })),
      treeButton("", hidden ? "hidden" : "eye", (hidden ? "Show " : "Hide ") + name,
        () => run("browser.visibility", { bodies: [name], visible: hidden }))
    )
    return row
  }))
  $("#history").replaceChildren(...ui.features.map(f =>
    treeButton(f.name, f.kind, "Inspect " + f.name, () => {
      const reply = run("timeline.inspect", { id: f.id }, true)
      if (!reply?.fields) return
      const key = Object.keys(reply.fields).find(k => k.endsWith("_expr") && reply.fields[k])
      if (key) prepare("timeline.edit", { id: f.id, key, value: reply.fields[key] })
      else $("#result").showModal()
    })
  ))
}

const fmt = (v, unit = "") => v == null ? "—" :
  v.toLocaleString("en-US", { maximumFractionDigits: 2 }) + unit
function rows(selector, entries) {
  $(selector).replaceChildren(...entries.flatMap(([label, value]) => {
    const dt = document.createElement("dt"), dd = document.createElement("dd")
    if (selector === "#dimensions") dt.className = "axis"
    dt.textContent = label
    dd.textContent = value
    return [dt, dd]
  }))
}
function inspect() {
  const body = ui.selected.length === 1 && measures.bodies.find(b => b.name === ui.selected[0])
  const scope = body || measures
  $("#subject").textContent = body ? body.name : ui.title
  $("#subtitle").textContent = body ? body.material :
    measures.body_count + (measures.body_count === 1 ? " body" : " bodies") + " · " + ui.features.length + " features"
  rows("#dimensions", ["X", "Y", "Z"].map((axis, i) => [axis, fmt(scope.aabb?.size[i], " mm")]))
  rows("#properties", [
    ["Volume", fmt(scope.volume, " mm³")],
    ["Area", fmt(scope.surface_area_mm2 ?? scope.total_surface_area_mm2, " mm²")],
    ["Mass", fmt(scope.mass_g ?? scope.total_mass_g, " g")]
  ])
  rows("#geometry", ["faces", "edges", "triangles"].map(k => [
    k[0].toUpperCase() + k.slice(1), fmt(body ? body[k] : measures.bodies.reduce((sum, b) => sum + b[k], 0))
  ]))
}

function sync(measure = true) {
  ui = cad.ui()
  if (measure) measures = cad.measure()
  $("#tabs").replaceChildren(...ui.tabs.map(t => new Option(t.title, t.id, false, t.id === ui.active)))
  $("#browser").hidden = !ui.browser
  $("#inspector").hidden = !ui.inspector
  $("#undo").disabled = !ui.undo
  $("#redo").disabled = !ui.redo
  for (const el of all("[data-format]")) el.disabled = !measures.body_count
  for (const [selector, active] of [
    ['[data-key="b"]', ui.browser], ['[data-key="i"]', ui.inspector],
    ['[data-key="g"]', ui.grid], ["#wire", ui.mode.endsWith(".Wireframe")]
  ]) $(selector).setAttribute("aria-pressed", active)
  showTree()
  inspect()
  redraw()
}

function run(cmd, params = {}, showReply = false) {
  const reply = cad.exec(cmd, params)
  if (showReply) {
    $("#result pre").textContent = JSON.stringify(reply, null, 2)
    $("#last").hidden = false
  }
  status(reply.error || cmd + " complete", !reply.ok)
  sync()
  return reply
}

function prepare(cmd, params) {
  input.value = cmd + " " + JSON.stringify(params)
  input.focus()
  input.setSelectionRange(cmd.length + 1, input.value.length)
  palette.hidden = true
}
function templates() {
  const [x, y, z] = measures.aabb?.max || [-5, 0, 0]
  const body = ui.selected[0] || measures.bodies.at(-1)?.name
  return {
    "solid.box": { length: 30, width: 20, height: 10, corner: [x + 5, 0, 0] },
    "solid.cylinder": { radius: 10, height: 20, base: [x + 15, 0, 0] },
    "solid.sphere": { radius: 12, center: [x + 17, y / 2, z / 2] },
    "solid.hole": { body, diameter: 6 },
    "view.fit": {}, "view.iso": {}, "view.grid": {}, "view.projection": {},
    "select.clear": {}, "timeline.list": {}, "edit.undo": {}, "edit.redo": {}
  }
}
function suggest() {
  const query = input.value.trim().toLowerCase()
  const choices = Object.entries(templates()).filter(([cmd]) => cmd.includes(query))
  palette.hidden = !choices.length || !ui.palette
  palette.replaceChildren(...choices.map(([cmd, params]) => {
    const button = document.createElement("button")
    button.type = "button"
    button.textContent = cmd
    button.onmousedown = e => e.preventDefault()
    button.onclick = () => prepare(cmd, params)
    return button
  }))
}
input.onfocus = () => {
  cad.key("/")
  ui = cad.ui()
  suggest()
}
input.oninput = suggest
input.onblur = () => {
  cad.key("enter")
  palette.hidden = true
}
$("#command").onsubmit = event => {
  event.preventDefault()
  const match = input.value.trim().match(/^([^\s{]+)\s*(.*)$/)
  if (!match) return input.focus()
  try {
    const args = JSON.parse(match[2] || "{}")
    if (!args || Array.isArray(args) || typeof args !== "object") throw Error("Expected a JSON object")
    if (run(match[1], args, true).ok) {
      input.value = ""
      input.blur()
    }
  } catch (error) { status(error.message, true) }
}
$("#last").onclick = () => $("#result").showModal()
$("#new").onclick = () => run("tab.new", { title: "Untitled " + ui.tabs.length })
$("#tabs").onchange = event => run("tab.switch", { id: Number(event.target.value) })
$("#undo").onclick = () => run("edit.undo")
$("#redo").onclick = () => run("edit.redo")
$("#wire").onclick = () => run("view.mode", { mode: ui.mode.endsWith(".Wireframe") ? "shaded_with_edges" : "wireframe" })
for (const el of all("[data-tool]")) el.onclick = () => {
  const cmd = "solid." + el.dataset.tool
  prepare(cmd, templates()[cmd])
}
for (const el of all("[data-format]")) el.onclick = () => {
  const format = el.dataset.format
  const url = URL.createObjectURL(cad.file(format))
  const link = document.createElement("a")
  link.href = url
  link.download = ui.title.replace(/[^\w-]+/g, "-") + "." + format
  link.click()
  setTimeout(() => URL.revokeObjectURL(url), 10000)
  status("Exported " + link.download)
}

function shortcut(key) {
  if (key === "/") return input.focus()
  if (key === "w") return $("#wire").click()
  if (!cad.key(key)) return
  if (compact.matches && (key === "b" || key === "i")) {
    const next = cad.ui()
    if (next.browser && next.inspector) cad.key(key === "b" ? "i" : "b")
  }
  sync(false)
}
for (const el of all("[data-key]")) el.onclick = () => shortcut(el.dataset.key)
document.onkeydown = event => {
  if (!cad || $("#result").open) return
  const key = event.key.toLowerCase()
  if (event.target === input) {
    if (key === "escape") input.blur()
    return
  }
  if (event.target === $("#tabs") || event.altKey) return
  if (event.ctrlKey || event.metaKey) {
    if (key !== "z" && key !== "y") return
    $(key === "y" || event.shiftKey ? "#redo" : "#undo").click()
  } else if (["/", "f", "g", "w", "i", "b", "0", "1", "2", "3", "escape"].includes(key)) {
    shortcut(key)
  } else return
  event.preventDefault()
}

function point(event) {
  const r = canvas.getBoundingClientRect()
  return [Math.floor((event.clientX - r.left) * canvas.width / r.width),
          Math.floor((event.clientY - r.top) * canvas.height / r.height)]
}
canvas.oncontextmenu = e => e.preventDefault()
canvas.onpointerdown = e => {
  if (!e.isPrimary) return
  canvas.focus()
  canvas.setPointerCapture(e.pointerId)
  canvas.classList.add("drag")
  cad.down(...point(e), e.button !== 0 || e.shiftKey)
  redraw()
}
canvas.onpointermove = e => {
  if (!canvas.hasPointerCapture(e.pointerId)) return
  cad.move(...point(e))
  redraw()
}
canvas.onpointerup = e => {
  if (!canvas.hasPointerCapture(e.pointerId)) return
  cad.up(...point(e))
  canvas.releasePointerCapture(e.pointerId)
  canvas.classList.remove("drag")
  sync(false)
}
canvas.onlostpointercapture = () => {
  if (canvas.classList.contains("drag")) cad.key("cancel")
  canvas.classList.remove("drag")
}
canvas.addEventListener("wheel", e => {
  e.preventDefault()
  cad.wheel(e.deltaY * ([1, 16, canvas.clientHeight][e.deltaMode] || 1))
  redraw()
}, { passive: false })

try {
  cad = await openSession()
  function layout() {
    const state = cad.ui()
    if (state.browser === compact.matches) cad.key("b")
    if (state.inspector === compact.matches) cad.key("i")
    sync()
  }
  compact.addEventListener("change", layout)
  layout()
  new ResizeObserver(redraw).observe(canvas)
  window.addEventListener("pagehide", e => { if (!e.persisted) cad.close() })
  document.body.inert = false
  status("Ready")
} catch (error) { report(error) }
