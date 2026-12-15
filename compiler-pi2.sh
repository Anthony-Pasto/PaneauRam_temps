#!/usr/bin/env bash
#Créer AI au complet
set -eus

cd -- "$(dirname -- "$0")"
outils="${OUTILS_PI2:-$HOME/outils}"
compilateur="$outils/gcc-linaro-7.4.1-2019.02-x86_64_arm-linux-gnueabihf/bin/arm-linux-gnueabihf-g++"
mqtt="$outils/mqtt-arm"

if [ ! -x "$compilateur" ] || [ ! -f "$mqtt/include/mosquitto.h" ] || [ ! -f "$mqtt/lib/libmosquitto.so" ]; then
    printf 'Compilateur ARM ou bibliothèque Mosquitto manquants dans %s.\n' "$outils" >&2
    exit 1
fi

travail=$(mktemp -d)
trap 'rm -rf -- "$travail"' EXIT

# Compiler à part pour garder les fichiers objets du PC hors de la compilation ARM.
cp Makefile "$travail/"
for dossier in peneau balance powermeteur melangeur; do
    mkdir "$travail/$dossier"
    cp "$dossier/"*.cpp "$dossier/"*.h "$dossier/makefile" "$travail/$dossier/"
done

make -C "$travail" all CXX="\"$compilateur\"" \
    CPPFLAGS="-isystem \"$mqtt/include\"" \
    LDLIBS="-static-libstdc++ -static-libgcc -L\"$mqtt/lib\" -Wl,-rpath-link,\"$mqtt/lib\" -lmosquitto"

install -d pi2
install -m 755 "$travail/peneau/panneau" "$travail/balance/balance" \
    "$travail/powermeteur/powermeteur" "$travail/melangeur/melangeur" pi2/
printf '\nExécutables ARM prêts dans pi2/.\n'

if [ "${ENVOI_PI2:-1}" = 0 ] || [ ! -f .pi2-destinations ]; then
    exit 0
fi

# Sous WSL, le réseau Docker peut masquer les adresses des Pi.
ssh_pi2="${SSH_PI2:-ssh}"
options_ssh=()
if [ -z "${SSH_PI2:-}" ] && command -v powershell.exe >/dev/null 2>&1 && command -v wslpath >/dev/null 2>&1; then
    printf -v relais '%q' "$PWD/relais-ssh-pi2.sh"
    options_ssh+=(-o "ProxyCommand=bash $relais %h %p")
    profil_windows=$(powershell.exe -NoProfile -NonInteractive -Command '[Console]::Write($env:USERPROFILE)' </dev/null)
    hotes_connus="$(wslpath -u "$profil_windows")/.ssh/known_hosts"
    if [ -r "$hotes_connus" ]; then
        options_ssh+=(-o "UserKnownHostsFile=~/.ssh/known_hosts \"$hotes_connus\"")
    fi
fi

echec=0
while IFS=$' \t\r' read -r programme cible dossier || [ -n "$programme" ]; do
    case "$programme" in
        ""|\#*) continue ;;
        panneau|balance|powermeteur|melangeur) ;;
        *)
            printf 'Programme inconnu dans .pi2-destinations : %s\n' "$programme" >&2
            echec=1
            continue ;;
    esac
    if [ -z "$cible" ]; then
        printf 'Adresse SSH manquante pour %s.\n' "$programme" >&2
        echec=1
        continue
    fi

    dossier="${dossier:-Projets/Anthony}"
    dossier="${dossier#\~/}"
    printf -v dossier_ssh '%q' "$dossier"
    exe="pi2/$programme"
    empreinte=$(sha256sum "$exe")
    empreinte="${empreinte%% *}"

    printf 'Envoi de %s vers %s…\n' "$programme" "$cible"
    if "$ssh_pi2" "${options_ssh[@]}" -T -o ConnectTimeout=8 -- "$cible" "
        set -eu
        dossier=$dossier_ssh
        case \"\$dossier\" in /*) ;; *) dossier=\"\$HOME/\$dossier\" ;; esac
        if [ ! -d \"\$dossier\" ]; then
            printf 'Dossier introuvable sur le Pi : %s\\n' \"\$dossier\" >&2
            exit 1
        fi
        temporaire=\$(mktemp \"\$dossier/.$programme.XXXXXX\")
        trap 'rm -f -- \"\$temporaire\"' EXIT
        cat > \"\$temporaire\"
        somme=\$(sha256sum \"\$temporaire\")
        if [ \"\${somme%% *}\" != '$empreinte' ]; then
            echo 'Envoi incomplet, somme SHA-256 différente.' >&2
            exit 1
        fi
        chmod 755 \"\$temporaire\"
        mv -fT -- \"\$temporaire\" \"\$dossier/$programme\"
    " < "$exe"; then
        printf '%s installé sur %s.\n' "$programme" "$cible"
    else
        printf 'Échec de l’envoi de %s vers %s.\n' "$programme" "$cible" >&2
        echec=1
    fi
done < .pi2-destinations

exit "$echec"
