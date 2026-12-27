#!/usr/bin/env bash
# Read-only checks. No programs in the Windows folder are launched.
set -eu
app=io.github.tuturu742.spinus
base="$HOME/.local/share/Spinus DAW/windows"
programs="$base/prefix/drive_c/Program Files"
for program in 'Native Instruments/Native Access/Native Access' 'Spitfire Audio/Spitfire Audio' 'SINE Player/SINE Player' 'Common Files/Native Instruments/NTK/NTKDaemon'; do
    if [[ -f "$programs/$program.exe" || -f "$programs (x86)/$program.exe" ]]; then
        echo "${program##*/} installed"
    else
        echo "${program##*/} missing from the default locations"
    fi
done
if [[ -f "$base/bridged/vst3/SINE Player.vst3/Contents/x86_64-win/SINE Player.vst3" ]]; then
    echo "SINE Player VST3 bridge present"
fi
settings="$HOME/.var/app/$app/config/Spinus DAW"
for list in plugin-list problem-plugins; do
    if grep -Fqi 'SINE Player' "$settings/$list.xml" 2>/dev/null; then
        echo "SINE Player found in Flatpak $list"
    fi
done
echo "In Options > Windows plugins > Plugin managers, launch an installed manager."
echo "Close it after downloads finish and check the Browser for the instrument."
