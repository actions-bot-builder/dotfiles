#!/usr/bin/env bash
set -eu
apps_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

if [ "${GUARD_CPP_ANY:-false}" = "true" ] && [ "${CPP_ANY:-false}" != "true" ]; then
  make -C "$apps_root" test DOTFILES_TSAN=1
  exit 0
fi

if [ "${RUN_COMMON_QT:-false}" = "true" ];         then make -C "$apps_root/libs/common-qt" test; fi
if [ "${RUN_CLIPHIST:-false}" = "true" ];          then make -C "$apps_root/cliphist-gui" test; fi
if [ "${RUN_MYMEDIA:-false}" = "true" ];           then make -C "$apps_root/mymedia" test; fi
if [ "${RUN_MUSICPLAYER:-false}" = "true" ];       then make -C "$apps_root/musicplayer" test; fi
if [ "${RUN_ZETTELKASTEN:-false}" = "true" ];      then make -C "$apps_root/zettelkasten-app" test; fi
if [ "${RUN_SOUNDBOARD:-false}" = "true" ];        then make -C "$apps_root/soundboard" test; fi
if [ "${RUN_KANATA_VIEWER:-false}" = "true" ];     then make -C "$apps_root/kanata-viewer" test; fi
if [ "${RUN_OSD_OVERLAY:-false}" = "true" ];       then make -C "$apps_root/osd-overlay" test; fi
if [ "${RUN_PROMPTER:-false}" = "true" ];          then make -C "$apps_root/prompter" test; fi
if [ "${RUN_EVERYTHING_SEARCH:-false}" = "true" ]; then make -C "$apps_root/everything-search" test; fi
if [ "${RUN_GITGUI:-false}" = "true" ];            then make -C "$apps_root/gitgui" test; fi
if [ "${RUN_PIE_MENU:-false}" = "true" ];          then make -C "$apps_root/pie_menu" test; fi
if [ "${RUN_YEK_PROMPT:-false}" = "true" ];        then make -C "$apps_root/yek-prompt" test; fi
ccache -s
