# Builds Evil Dead: A Fistful of Boomstick for Windows from your own Xbox disc (build.bat).
# It:
#   1. finds your disc image (.iso / .xiso) or a folder with the disc's files,
#   2. downloads a compiler and build tools into the .tools folder (about 600 MB, once),
#   3. gets the xboxrecomp toolkit at the exact version this port was made with,
#   4. copies the game's files off your disc,
#   5. translates the game's program (default.xbe) to C,
#   6. compiles it and puts the finished game in the pc-build folder.
# Nothing from the game is downloaded or included in this project. See HOW-THE-RELEASE-WORKS.md.
param([string]$Disc, [switch]$SkipLift)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'          # makes Invoke-WebRequest much faster
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$Root  = Split-Path -Parent $MyInvocation.MyCommand.Path
$Tools = Join-Path $Root '.tools'
$Out   = Join-Path $Root 'pc-build'
$Build = Join-Path $Root 'build\win'
New-Item -ItemType Directory -Force -Path $Tools | Out-Null

# The toolkit version this port is made for, plus our changes to it (patches/).
$ToolkitCommit = '37b61d589168adee3680fabd51805ee81427bf07'   # xboxrecomp v0.18.0

function Step($n, $text) { Write-Host ""; Write-Host "== $n/6  $text" -ForegroundColor Cyan }
function Fwd($p) { $p -replace '\\', '/' }

# A CMake build folder remembers the full path it was made in. If this folder has been
# moved or copied (say from Downloads to another drive), start that build folder over.
function Reset-IfMoved($dir) {
    $cache = Join-Path $dir 'CMakeCache.txt'
    if (-not (Test-Path $cache)) { return }
    $line = Select-String -Path $cache -Pattern '^CMAKE_CACHEFILE_DIR:INTERNAL=(.*)$' | Select-Object -First 1
    $was = if ($line) { $line.Matches[0].Groups[1].Value } else { '' }
    if ((Fwd $was) -ne (Fwd (Resolve-Path $dir).Path)) {
        Write-Host "This folder was moved; starting the compile over in $dir"
        Remove-Item -Recurse -Force $dir
    }
}

# Download a zip (or wheel, which is a zip) into .tools\<name> once. Returns the folder
# that holds $Check, which for most zips is the single folder inside.
function Get-Tool($name, $url, $check, $sha256) {
    $dest = Join-Path $Tools $name
    $found = $null
    if (Test-Path $dest) {
        if (Test-Path (Join-Path $dest $check)) { return $dest }
        $found = Get-ChildItem -Path $dest -Directory -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName } |
                 Where-Object { Test-Path (Join-Path $_ $check) } | Select-Object -First 1
        if ($found) { return $found }
    }
    Write-Host "Downloading $name..."
    $zip = Join-Path $Tools "$name.zip"
    Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
    if ($sha256 -and ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $sha256.ToUpper())) {
        Remove-Item $zip; throw "The download of $name did not match its checksum. Try again later."
    }
    if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    & tar.exe -xf $zip -C $dest
    if ($LASTEXITCODE -ne 0) { Expand-Archive -Path $zip -DestinationPath $dest -Force }
    Remove-Item $zip
    if (Test-Path (Join-Path $dest $check)) { return $dest }
    $found = Get-ChildItem -Path $dest -Directory | ForEach-Object { $_.FullName } |
             Where-Object { Test-Path (Join-Path $_ $check) } | Select-Object -First 1
    if (-not $found) { throw "The download of $name did not contain $check" }
    return $found
}

# ---------- 1. the disc ----------
Step 1 'Finding your disc'
if (-not $Disc) {
    $near = @($Root, (Split-Path $Root -Parent)) | Where-Object { $_ } |
            ForEach-Object { Get-ChildItem -Path $_ -Include *.iso, *.xiso -Recurse -Depth 2 -File -ErrorAction SilentlyContinue } |
            Where-Object { $_.Name -like '*Fistful*' -and $_.FullName -notlike "$Root\.tools\*" } | Select-Object -First 1
    if ($near) { $Disc = $near.FullName; Write-Host "Found $Disc" }
}
if (-not $Disc) {
    Add-Type -AssemblyName System.Windows.Forms
    $dlg = New-Object System.Windows.Forms.OpenFileDialog
    $dlg.Title = 'Pick your Evil Dead: A Fistful of Boomstick disc image, or default.xbe in a folder of its files'
    $dlg.Filter = 'Xbox disc image (*.iso;*.xiso)|*.iso;*.xiso|The game program, in a folder of the disc''s files (default.xbe)|default.xbe'
    if ($dlg.ShowDialog() -ne 'OK') { throw 'No disc picked.' }
    $Disc = $dlg.FileName
}
$Disc = (Resolve-Path $Disc).Path
if ((Split-Path $Disc -Leaf) -ieq 'default.xbe') { $Disc = Split-Path $Disc -Parent }   # a folder of files

# ---------- 2. build tools ----------
Step 2 'Getting the build tools (first time only)'
$llvm  = Get-Tool 'llvm-mingw' 'https://github.com/mstorsjo/llvm-mingw/releases/download/20241217/llvm-mingw-20241217-ucrt-x86_64.zip' 'bin\x86_64-w64-mingw32-clang.exe'
$cmake = Join-Path (Get-Tool 'cmake' 'https://github.com/Kitware/CMake/releases/download/v3.30.5/cmake-3.30.5-windows-x86_64.zip' 'bin\cmake.exe') 'bin\cmake.exe'
$ninja = Join-Path (Get-Tool 'ninja' 'https://github.com/ninja-build/ninja/releases/download/v1.12.1/ninja-win.zip' 'ninja.exe') 'ninja.exe'
$pyDir = Get-Tool 'python' 'https://www.python.org/ftp/python/3.12.7/python-3.12.7-embed-amd64.zip' 'python.exe'
$sdl   = Join-Path (Get-Tool 'sdl2' 'https://github.com/libsdl-org/SDL/releases/download/release-2.30.9/SDL2-devel-2.30.9-mingw.zip' 'x86_64-w64-mingw32\lib\libSDL2.a') 'x86_64-w64-mingw32'
# Git, only for "git apply" of our toolkit changes (patches/xboxrecomp-fob.patch)
$git   = Join-Path (Get-Tool 'mingit' 'https://github.com/git-for-windows/git/releases/download/v2.47.1.windows.1/MinGit-2.47.1-64-bit.zip' 'cmd\git.exe') 'cmd\git.exe'
# Python packages, as wheels straight from PyPI (pinned, checksummed): capstone is the
# disassembler the recompiler uses; numpy and Pillow draw the HD copyright screen.
$pylib = Join-Path $Tools 'pylib'
$wheels = @(
    @{ Name = 'capstone'; Url = 'https://files.pythonhosted.org/packages/70/39/2138d890a8e827636b9de9924fbc8527fe83e38b6d26605b30ac55e30ebe/capstone-5.0.7-py3-none-win_amd64.whl'; Sha = '4ab8bcb7da8f221ff45926ca168ca33e76f7237d06fbf3c10780002faa2670e1' },
    @{ Name = 'numpy';    Url = 'https://files.pythonhosted.org/packages/a6/84/fa11dad3404b7634aaab50733581ce11e5350383311ea7a7010f464c0170/numpy-2.1.3-cp312-cp312-win_amd64.whl'; Sha = '0d30c543f02e84e92c4b1f415b7c6b5326cbe45ee7882b6b77db7195fb971e3a' },
    @{ Name = 'PIL';      Url = 'https://files.pythonhosted.org/packages/57/97/73f756c338c1d86bb802ee88c3cab015ad7ce4b838f8a24f16b676b1ac7c/pillow-11.0.0-cp312-cp312-win_amd64.whl'; Sha = '8ec4a89295cd6cd4d1058a5e6aec6bf51e0eaaf9714774e1bfac7cfc9051db47' }
)
foreach ($w in $wheels) {
    if (Test-Path (Join-Path $pylib "$($w.Name)\__init__.py")) { continue }
    Write-Host "Downloading $($w.Name)..."
    $whl = Join-Path $Tools "$($w.Name).zip"
    Invoke-WebRequest -Uri $w.Url -OutFile $whl -UseBasicParsing
    if ((Get-FileHash $whl -Algorithm SHA256).Hash -ne $w.Sha.ToUpper()) { Remove-Item $whl; throw "The download of $($w.Name) did not match its checksum. Try again later." }
    New-Item -ItemType Directory -Force -Path $pylib | Out-Null
    & tar.exe -xf $whl -C $pylib                 # a wheel is a zip: unpacked, it is importable
    if ($LASTEXITCODE -ne 0) { Expand-Archive -Path $whl -DestinationPath $pylib -Force }
    Remove-Item $whl
}
# the embedded Python ignores the script's folder and PYTHONPATH unless its ._pth file is removed
Get-ChildItem -Path $pyDir -Filter 'python*._pth' | Remove-Item -Force
$py = Join-Path $pyDir 'python.exe'
$env:PYTHONPATH = $pylib

# ---------- 3. the toolkit ----------
Step 3 'Getting the xboxrecomp toolkit'
$xr = Join-Path $Tools 'xboxrecomp'
$stamp = Join-Path $xr '.fob-patched'
$patch = Join-Path $Root 'patches\xboxrecomp-fob.patch'
$want = "$ToolkitCommit $((Get-FileHash $patch -Algorithm SHA256).Hash)"
if (-not ((Test-Path $stamp) -and ((Get-Content $stamp -Raw).Trim() -eq $want))) {
    # A fresh copy each time the commit or our patch changes, so a patch never applies twice.
    if (Test-Path $xr) { Remove-Item -Recurse -Force $xr }
    $src = Get-Tool 'xboxrecomp-src' "https://codeload.github.com/sp00nznet/xboxrecomp/zip/$ToolkitCommit" 'CMakeLists.txt'
    Move-Item $src $xr
    Remove-Item -Recurse -Force (Join-Path $Tools 'xboxrecomp-src') -ErrorAction SilentlyContinue
    Push-Location $xr
    try { & $git apply --whitespace=nowarn $patch; if ($LASTEXITCODE -ne 0) { throw 'Our changes to the toolkit did not apply.' } }
    finally { Pop-Location }
    Set-Content -Path $stamp -Value $want -Encoding ASCII
}
Write-Host "xboxrecomp $($ToolkitCommit.Substring(0, 7)) with this port's changes"

# ---------- 4. the game's files ----------
Step 4 'Copying the game''s files from your disc (about 1.1 GB, first time only)'
$gameDir = Join-Path $Out 'game'
& $py (Join-Path $Root 'tools\extract_disc.py') $xr $Disc $gameDir
if ($LASTEXITCODE -ne 0) { throw 'Could not read the disc.' }
$xbe = Get-ChildItem $gameDir -Filter 'default.xbe' | Select-Object -First 1

# ---------- 5. program -> C ----------
Step 5 'Translating the program to C (a few minutes)'
$gen = Join-Path $Root 'src\recomp\gen'
$liftArgs = @((Join-Path $Root 'tools\lift.py'), $xr, $xbe.FullName, $gen)
if ($SkipLift -and (Test-Path (Join-Path $gen 'recomp_dispatch.c'))) { Write-Host 'Skipped (-SkipLift)' }
else {
    & $py @liftArgs
    if ($LASTEXITCODE -ne 0) { throw 'Translation failed.' }
}

# ---------- 6. compile + package ----------
Step 6 'Compiling (10-20 minutes the first time)'
$env:PATH = "$llvm\bin;$(Split-Path $ninja);$env:PATH"
Reset-IfMoved $Build
& $cmake -S $Root -B $Build -G Ninja "-DCMAKE_MAKE_PROGRAM=$(Fwd $ninja)" -DCMAKE_BUILD_TYPE=Release `
    "-DCMAKE_TOOLCHAIN_FILE=$(Fwd (Join-Path $Root 'mingw-toolchain.cmake'))" "-DLLVM_MINGW=$(Fwd $llvm)" `
    "-DXBOXRECOMP_DIR=$(Fwd $xr)" "-DSDL2_MINGW=$(Fwd $sdl)"
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
& $ninja -C $Build
if ($LASTEXITCODE -ne 0) { throw 'Compiling failed.' }

New-Item -ItemType Directory -Force -Path $Out | Out-Null
foreach ($f in 'fistful_of_boomstick.exe', 'Launcher.exe', 'xboxrecomp_lgpl.dll') { Copy-Item (Join-Path $Build $f) $Out -Force }
Copy-Item (Join-Path $Root 'dist\README.txt') $Out -Force
# Licences: the toolkit's (MIT), and the LGPL with the source of xboxrecomp_lgpl.dll.
$lic = Join-Path $Out 'licenses'
New-Item -ItemType Directory -Force -Path $lic | Out-Null
Copy-Item (Join-Path $xr 'LICENSE') (Join-Path $lic 'xboxrecomp-LICENSE.txt') -Force
Copy-Item (Join-Path $xr 'NOTICE') (Join-Path $lic 'xboxrecomp-NOTICE.txt') -Force
Copy-Item (Join-Path $xr 'LICENSES\LGPL-2.1.txt') (Join-Path $lic 'LGPL-2.1.txt') -Force
Copy-Item (Join-Path $Root 'docs\LICENSING.md') (Join-Path $lic 'LICENSING.md') -Force
Copy-Item (Join-Path $Root 'tools\fonts\OFL-Creepster.txt') $lic -Force

# The HD copyright screen, redrawn from your disc's own gfx\LGL.xmf (optional: the game
# shows the original if it is missing).
$lgl = Get-ChildItem -Path $gameDir -Recurse -Filter 'LGL.xmf' -ErrorAction SilentlyContinue | Select-Object -First 1
if ($lgl) {
    & $py (Join-Path $Root 'tools\legalpack.py') $lgl.FullName (Join-Path $Out 'textures')
    if ($LASTEXITCODE -ne 0) { Write-Host 'The HD copyright screen could not be made; the game will show the original.' -ForegroundColor Yellow }
}
Write-Host ""
Write-Host "Done. Your game is in $Out - start Launcher.exe." -ForegroundColor Green
