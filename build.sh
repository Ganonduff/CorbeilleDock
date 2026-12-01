#!/bin/sh
# Compilation croisée depuis Linux (MinGW-w64). Sous Windows avec MSYS2 :
# mêmes commandes sans le préfixe x86_64-w64-mingw32-.
set -e
x86_64-w64-mingw32-windres app.rc -O coff -o app.res
x86_64-w64-mingw32-g++ -std=c++17 -O2 -s -static -municode -mwindows \
  -finput-charset=UTF-8 -fexec-charset=UTF-8 -Wall \
  main.cpp app.res -o CorbeilleDock.exe \
  -lshell32 -lole32 -loleaut32 -luuid -lgdiplus -lshlwapi -ldwmapi -lpropsys -ladvapi32 -lwinhttp
