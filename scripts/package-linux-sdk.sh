#!/usr/bin/env bash
# Package a portable Linux x86_64 Hua SDK tarball with SHA-256 manifest and install.sh.
# Usage: bash scripts/package-linux-sdk.sh [build_dir] [output_tarball]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${1:-$ROOT/tests/build-linux}"
OUT_TAR="${2:-$BUILD_DIR/hua-linux-x86_64-sdk.tar.gz}"

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
SDK="$STAGE/hua-sdk"

cmake --install "$BUILD_DIR" --prefix "$SDK"

# Generate SHA-256 manifest for all installed SDK files
python3 - "$SDK" <<'PYEOF'
import hashlib, json, sys
from pathlib import Path

sdk = Path(sys.argv[1]).resolve()
manifest_path = sdk / "manifest.json"
manifest = json.loads(manifest_path.read_text(encoding="utf-8")) if manifest_path.is_file() else {"schema": "hua.sdk.v1"}
source_modules = manifest.setdefault("source_modules", {})
files = manifest.setdefault("files", {})
for p in sorted(sdk.rglob("*")):
    if not p.is_file() or p == manifest_path:
        continue
    rel = p.relative_to(sdk).as_posix()
    data = p.read_bytes()
    entry = files.get(rel, {})
    entry["bytes"] = len(data)
    entry["sha256"] = hashlib.sha256(data).hexdigest()
    if rel.startswith("src/std/") and rel.endswith(".hua"):
        entry["role"] = "stdlib_source"
        source_modules[f"std.{p.stem}"] = rel
    else:
        entry.setdefault("role", "runtime" if rel.startswith("bin/") or rel.startswith("lib/") else "sdk")
    files[rel] = entry
manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
print(f"Manifest generated: {len(files)} files")
PYEOF

# Write one-command installer into the portable archive
cat > "$SDK/install.sh" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PREFIX="${1:-$HOME/.local/hua-sdk}"
mkdir -p "$PREFIX"
cp -a "$SRC/." "$PREFIX/"
rm -f "$PREFIX/install.sh"
"$PREFIX/bin/hua" version
echo ""
echo "Hua Linux SDK installed to: $PREFIX"
echo "Add the following to your ~/.bashrc or ~/.zshrc:"
echo "  export HUA_HOME=\"$PREFIX\""
echo "  export PATH=\"\$HUA_HOME/bin:\$PATH\""
EOF
chmod +x "$SDK/install.sh"

mkdir -p "$(dirname "$OUT_TAR")"
tar -C "$STAGE" -czf "$OUT_TAR" hua-sdk
echo "Packaged Linux SDK: $OUT_TAR ($(du -h "$OUT_TAR" | cut -f1))"
