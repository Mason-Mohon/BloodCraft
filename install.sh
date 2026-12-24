#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PREFIX_BIN="${HOME}/.local/bin"
APPS_DIR="${HOME}/.local/share/applications"
ICON_SVG_DIR="${HOME}/.local/share/icons/hicolor/scalable/apps"
ICON_PNG_DIR="${HOME}/.local/share/icons/hicolor/256x256/apps"

export PATH="${HOME}/.blood/bin:${PATH}"

cd "${ROOT_DIR}"
echo "Building BloodCraft release binaries..."
blood load .
blood build bloodcraft.main --release --opt 3 --lto thin -o "${ROOT_DIR}/bloodcraft"
blood build bloodcraft_cli.main --release --opt 3 --lto thin -o "${ROOT_DIR}/bloodcraft-cli"
blood build bloodcraft_bench.main --release --opt 3 --lto thin -o "${ROOT_DIR}/bloodcraft-bench"

mkdir -p "${PREFIX_BIN}" "${APPS_DIR}" "${ICON_SVG_DIR}" "${ICON_PNG_DIR}"
install -m 755 "${ROOT_DIR}/bloodcraft" "${PREFIX_BIN}/bloodcraft"
install -m 755 "${ROOT_DIR}/bloodcraft-cli" "${PREFIX_BIN}/bloodcraft-cli"
install -m 755 "${ROOT_DIR}/bloodcraft-bench" "${PREFIX_BIN}/bloodcraft-bench"

cat <<'SVG' > "${ICON_SVG_DIR}/bloodcraft.svg"
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
  <rect width="256" height="256" rx="52" fill="#181214"/>
  <rect x="6" y="6" width="244" height="244" rx="46" fill="none" stroke="#4c232c" stroke-width="4"/>
  <g transform="translate(48, 36) scale(5.0)">
    <path fill="#eb384c" d="M16 1 30 9 16 17 2 9Z"/>
    <path fill="#a81c2c" d="M2 12 14.5 19.2V35L2 27.5Z"/>
    <path fill="#ff6675" d="M17.5 19.2 30 12V18L17.5 25.2Zm0 9.8L30 21.8v5.7L17.5 35Z"/>
  </g>
</svg>
SVG

if command -v magick >/dev/null 2>&1; then
  magick -background none "${ICON_SVG_DIR}/bloodcraft.svg" -resize 256x256 "${ICON_PNG_DIR}/bloodcraft.png"
  ICON_PATH="${ICON_PNG_DIR}/bloodcraft.png"
else
  ICON_PATH="${ICON_SVG_DIR}/bloodcraft.svg"
fi

cat <<DESKTOP > "${APPS_DIR}/bloodcraft.desktop"
[Desktop Entry]
Type=Application
Name=BloodCraft
GenericName=3D CAD
Comment=Parametric 3D CAD in Pure Blood
Exec=${PREFIX_BIN}/bloodcraft %F
Icon=${ICON_PATH}
Terminal=false
StartupNotify=true
StartupWMClass=BloodCraft
Categories=Graphics;3DGraphics;Engineering;
Keywords=cad;3d;parametric;sketch;step;stl;blood;bloodcraft;modeling;
MimeType=model/step;model/iges;model/stl;model/3mf;
Actions=demo;light;

[Desktop Action demo]
Name=Open Demo Bracket
Exec=${PREFIX_BIN}/bloodcraft --demo

[Desktop Action light]
Name=Open in Light Theme
Exec=${PREFIX_BIN}/bloodcraft --theme light
DESKTOP

if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database "${APPS_DIR}" || true
fi

echo "Installed BloodCraft to ${PREFIX_BIN}/bloodcraft, ${PREFIX_BIN}/bloodcraft-cli, and ${APPS_DIR}/bloodcraft.desktop"
