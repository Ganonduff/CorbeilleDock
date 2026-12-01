# Compile CorbeilleDock.exe sous Windows.
# - Ressources (icône, manifeste, version) : rc.exe du Windows SDK ($env:RC s'il est défini).
# - Code : LLVM-MinGW (https://github.com/mstorsjo/llvm-mingw) : $env:CLANG s'il est
#   défini, sinon clang++ trouvé dans le PATH, sinon C:\llvm-mingw\bin\clang++.exe.
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

$rc = $env:RC
if (-not $rc) {
    $rc = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\rc.exe" -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $rc -or -not (Test-Path $rc)) { throw "rc.exe introuvable (Windows SDK) : définis `$env:RC" }
$sdkVersion = Split-Path (Split-Path (Split-Path $rc -Parent) -Parent) -Leaf
$include = "${env:ProgramFiles(x86)}\Windows Kits\10\Include\$sdkVersion"

$clang = $env:CLANG
if (-not $clang) {
    $found = Get-Command clang++ -ErrorAction SilentlyContinue
    $clang = if ($found) { $found.Source } else { 'C:\llvm-mingw\bin\clang++.exe' }
}
if (-not (Test-Path $clang)) { throw "Compilateur introuvable : $clang (définis `$env:CLANG)" }

Push-Location $here
try {
    & $rc /nologo /I "$include\um" /I "$include\shared" /fo app.res app.rc
    if ($LASTEXITCODE -ne 0) { throw "Échec des ressources (rc.exe)" }
    & $clang --target=x86_64-w64-mingw32 -std=c++17 -O2 -s -static -municode -mwindows `
        -finput-charset=UTF-8 -fexec-charset=UTF-8 -Wall `
        main.cpp app.res -o CorbeilleDock.exe `
        -lshell32 -lole32 -loleaut32 -luuid -lgdiplus -lshlwapi -ldwmapi -lpropsys `
        -ladvapi32 -lwinhttp
    if ($LASTEXITCODE -ne 0) { throw "Échec de la compilation" }
} finally {
    Pop-Location
}
Write-Host "OK : $here\CorbeilleDock.exe"
