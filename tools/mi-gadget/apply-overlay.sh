#!/bin/bash
# Aplica un overlay (CONFIG_X=valor por línea) sobre el sdkconfig de un build existente.
# Hace falta porque board.sh usa -DSDKCONFIG=<build>/sdkconfig: los valores que ya están
# en ese archivo (incluido "# CONFIG_X is not set") ganan a SDKCONFIG_DEFAULTS.
# Uso: tools/mi-gadget/apply-overlay.sh <overlay> <build>/sdkconfig
# No imprime valores: el sdkconfig contiene el SDK token.
set -euo pipefail
overlay=${1:?overlay}; cfg=${2:?sdkconfig}
[ -f "$overlay" ] || { echo "no existe $overlay" >&2; exit 1; }
[ -f "$cfg" ] || { echo "no existe $cfg (compila primero)" >&2; exit 1; }
umask 077
tmp=$(mktemp "$cfg.XXXXXX")
cp "$cfg" "$tmp"
changed=0
while IFS= read -r line; do
    if [[ "$line" =~ ^(CONFIG_[A-Za-z0-9_]+)=(.*)$ ]]; then
        name=${BASH_REMATCH[1]}
    elif [[ "$line" =~ ^#\ (CONFIG_[A-Za-z0-9_]+)\ is\ not\ set$ ]]; then
        name=${BASH_REMATCH[1]}   # apagar una opción
    else
        continue
    fi
    if grep -qxF "$line" "$tmp"; then continue; fi
    grep -vE "^${name}=|^# ${name} is not set$" "$tmp" > "$tmp.n" || true
    mv "$tmp.n" "$tmp"
    printf '%s\n' "$line" >> "$tmp"
    echo "aplicado: $name"
    changed=1
done < "$overlay"
if [ $changed -eq 1 ]; then mv "$tmp" "$cfg"; chmod 600 "$cfg"; else rm -f "$tmp"; echo "sin cambios"; fi
