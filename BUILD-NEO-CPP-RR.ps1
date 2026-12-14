# BUILD-NEO-CPP-RR.ps1: build LarpCity Neo CPP-RR (100% pure C++ GPU layer, NO Rust) in release mode
# and install larp.exe + LarpNeo.exe into ..\LarpNeo-CPP-RR. Never touches ..\LarpNeo-RR or ..\Larp.
$ErrorActionPreference = 'Stop'
$src = $PSScriptRoot
$install = Join-Path (Split-Path $src -Parent) 'LarpNeo-CPP-RR'
$log = Join-Path $src 'build-neo-cpp-rr.log'
function Say($m) { Write-Host $m; Add-Content -Path $log -Value $m }
Set-Content -Path $log -Value "BUILD-NEO-CPP-RR $(Get-Date -Format s)"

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
$vsCmake = if ($vs) { Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake' } else { '' }
$cmakeOk = (Get-Command cmake -ErrorAction SilentlyContinue) -or ($vs -and (Test-Path "$vsCmake\CMake\bin\cmake.exe"))
$ninjaOk = (Get-Command ninja -ErrorAction SilentlyContinue) -or ($vs -and (Test-Path "$vsCmake\Ninja\ninja.exe"))
if (-not $cmakeOk) { $missing += 'CMake 3.28+' }
if (-not $ninjaOk) { $missing += 'Ninja' }
if ($missing.Count) {
  Say "MISSING TOOLS:"; $missing | ForEach-Object { Say "  - $_" }
  exit 2
}
Say "tools ok: VS=$vs SDK=$sdk"

$ErrorActionPreference = 'Continue'
$inc = 'ucrt', 'um', 'shared', 'winrt', 'cppwinrt' | ForEach-Object { "$kits\Include\$sdk\$_" }
$lib = 'ucrt', 'um' | ForEach-Object { "$kits\Lib\$sdk\$_\x64" }
$name = 'NeoC (pure C++ GPU + Ray Reconstruction)'
$cmd = "cd /d `"$src`" && `"$vcvars`" >nul && set `"INCLUDE=!INCLUDE!;$($inc -join ';')`" && set `"LIB=!LIB!;$($lib -join ';')`" && " +
       "set `"PATH=$kits\bin\$sdk\x64;$vsCmake\CMake\bin;$vsCmake\Ninja;!PATH!`" && " +
       "cmake --preset msvc-release `"-DLARP_BUILD=$name`" `"-DLARP_BUILD_TITLE=NeoC`" -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON -DLARP_GPU_LTCG=ON -DLARP_AVX2=ON -DLARP_CPP_GPU=ON -DLARP_RUST_GPU=OFF && cmake --build --preset msvc-release --target larp larp_launcher"
Say 'Configuring and building pure C++ GPU edition...'
cmd /v:on /c "$cmd 2>&1" | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE -ne 0) { Say "==== BUILD FAILED (exit $LASTEXITCODE). See build-neo-cpp-rr.log"; exit 1 }

$tree = Join-Path (Split-Path $src -Parent) 'larpcity-neo-cpp-build\msvc-release'
$exe = Get-ChildItem $tree -Recurse -Filter larp.exe -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
if (-not $exe) { Say "==== BUILD OK but larp.exe not found under $tree"; exit 1 }
$dest = Join-Path $install 'bin\larp.exe'
Copy-Item $exe.FullName $dest -Force
$launcher = Get-ChildItem $tree -Recurse -Filter NeoC.exe -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
if ($launcher) {
  try { Copy-Item $launcher.FullName (Join-Path $install 'NeoC.exe') -Force -ErrorAction Stop }
  catch { Say "==== WARNING: NeoC.exe was NOT updated: $($_.Exception.Message)" }
}
Say "==== BUILD OK, installed NeoC pure C++ build into $install"
