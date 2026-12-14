# BUILD-NEO-RR.ps1: build LarpCity Neo (the RR project's base) in release mode and install
# larp.exe into ..\LarpNeo-RR\bin. Run through BUILD-NEO-RR.cmd. Never touches ..\Larp.
#
# Based on Neo's own build.ps1 (VS 2022 Build Tools environment, newest Windows SDK added by hand).
$ErrorActionPreference = 'Stop'
$src = $PSScriptRoot
$install = Join-Path (Split-Path $src -Parent) 'LarpNeo-RR'
$log = Join-Path $src 'build-neo-rr.log'
function Say($m) { Write-Host $m; Add-Content -Path $log -Value $m }
Set-Content -Path $log -Value "BUILD-NEO-RR $(Get-Date -Format s)"

# ---- 1. tools ---------------------------------------------------------------------------------
$missing = @()
$installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
$vs = if (Test-Path "$installer\vswhere.exe") { & "$installer\vswhere.exe" -latest -products * -property installationPath } else { $null }
if (-not $vs) { $missing += 'Visual Studio 2022 Build Tools (Desktop development with C++)' }
$vcvars = if ($vs) { Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat' } else { '' }
if ($vs -and -not (Test-Path $vcvars)) { $missing += 'MSVC C++ x64 tools (vcvars64.bat not found)' }
$kits = "${env:ProgramFiles(x86)}\Windows Kits\10"
$sdk = $null
if (Test-Path "$kits\Include") {
  $sdk = (Get-ChildItem "$kits\Include" -Directory | Where-Object { Test-Path "$($_.FullName)\ucrt" } |
          Sort-Object { [version]$_.Name } | Select-Object -Last 1).Name
}
if (-not $sdk) { $missing += 'Windows 10/11 SDK' }
# CMake and Ninja: on PATH, or the ones Visual Studio ships (component "C++ CMake tools for Windows").
$vsCmake = if ($vs) { Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake' } else { '' }
$cmakeOk = (Get-Command cmake -ErrorAction SilentlyContinue) -or ($vs -and (Test-Path "$vsCmake\CMake\bin\cmake.exe"))
$ninjaOk = (Get-Command ninja -ErrorAction SilentlyContinue) -or ($vs -and (Test-Path "$vsCmake\Ninja\ninja.exe"))
if (-not $cmakeOk) { $missing += 'CMake 3.28+ (or VS component "C++ CMake tools for Windows")' }
if (-not $ninjaOk) { $missing += 'Ninja (or VS component "C++ CMake tools for Windows")' }
$rustup = Get-Command rustup -ErrorAction SilentlyContinue
if (-not $rustup) { $missing += 'rustup' }
elseif (-not ((& rustup toolchain list) -match '^1\.98\.1')) { Say 'Installing Rust toolchain 1.98.1...'; & rustup toolchain install 1.98.1 --profile minimal --target x86_64-pc-windows-msvc }
if ($missing.Count) {
  Say "MISSING TOOLS:"; $missing | ForEach-Object { Say "  - $_" }
  Say "Install them (Visual Studio Installer > Modify > Desktop development with C++ includes CMake/Ninja), then run again."
  exit 2
}
Say "tools ok: VS=$vs SDK=$sdk"

# ---- 2. Rust crates once online (cmake runs cargo --offline) ---------------------------------
# Native tools write progress to stderr; under 'Stop' PowerShell 5 would treat that as a failure.
$ErrorActionPreference = 'Continue'
Say 'Fetching Rust crates (online, once)...'
& cmd /c "rustup run 1.98.1 cargo fetch --manifest-path `"$(Join-Path $src 'third_party\larp\Cargo.toml')`" 2>&1" | Tee-Object -FilePath $log -Append | Out-Null
if ($LASTEXITCODE -ne 0) { Say "cargo fetch failed (exit $LASTEXITCODE); continuing, cmake will say if crates are missing" }

# ---- 3. configure + build (release) -------------------------------------------------------------
$inc = 'ucrt', 'um', 'shared', 'winrt', 'cppwinrt' | ForEach-Object { "$kits\Include\$sdk\$_" }
$lib = 'ucrt', 'um' | ForEach-Object { "$kits\Lib\$sdk\$_\x64" }
# LARP_CPP_GPU=OFF: Neo t7 turns its C++ GPU layer on by default, and a build with it runs on that layer only
# (src/ffi/rust_gpu_app.cpp), so none of our Rust patches (patches/rust/rr: Ray Reconstruction, streaming, v1.3.1)
# would run and the C++ layer is not complete (crash 2026-12-12 16:24: WaterTarget copy-back). Rust layer only.
$name = 'neo-rr (LarpCity Neo base, DLSS/RR project)'
$cmd = "cd /d `"$src`" && `"$vcvars`" >nul && set `"INCLUDE=!INCLUDE!;$($inc -join ';')`" && set `"LIB=!LIB!;$($lib -join ';')`" && " +
       "set `"PATH=$kits\bin\$sdk\x64;$vsCmake\CMake\bin;$vsCmake\Ninja;!PATH!`" && " +
       "cmake --preset msvc-release `"-DLARP_BUILD=$name`" `"-DLARP_BUILD_TITLE=LarpCity Neo RR`" -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON -DLARP_RUST_GPU=ON -DLARP_CPP_GPU=OFF && cmake --build --preset msvc-release --target larp larp_launcher"
Say 'Configuring and building (first build takes a while)...'
cmd /v:on /c "$cmd 2>&1" | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE -ne 0) { Say "==== BUILD FAILED (exit $LASTEXITCODE). See build-neo-rr.log"; exit 1 }

# ---- 4. install ---------------------------------------------------------------------------------
$tree = Join-Path (Split-Path $src -Parent) 'larpcity-neo-build\msvc-release'
$exe = Get-ChildItem $tree -Recurse -Filter larp.exe -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
if (-not $exe) { Say "==== BUILD OK but larp.exe not found under $tree"; exit 1 }
if (-not (Test-Path (Join-Path $install 'bin'))) {
  Say "==== BUILD OK: $($exe.FullName)"
  Say "Not installed: $install\bin does not exist yet. Extract the Neo FULL release zip as $install first, then run this again."
  exit 0
}
$dest = Join-Path $install 'bin\larp.exe'
if ((Test-Path $dest) -and -not (Test-Path "$dest.neo-release")) { Copy-Item $dest "$dest.neo-release" }
Copy-Item $exe.FullName $dest -Force
# Neo RR: the launcher (LarpNeo.exe) beside bin\, built from this source.
$launcher = Get-ChildItem $tree -Recurse -Filter LarpNeo.exe -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
if ($launcher) {
  try { Copy-Item $launcher.FullName (Join-Path $install 'LarpNeo.exe') -Force -ErrorAction Stop }
  catch { Say "==== WARNING: LarpNeo.exe was NOT updated (is the launcher open? close it and run this again): $($_.Exception.Message)" }
}
Say "==== BUILD OK, installed into $install\bin (release exe kept as larp.exe.neo-release)"
