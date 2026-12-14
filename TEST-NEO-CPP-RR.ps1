# TEST-NEO-CPP-RR.ps1: runs an automated verification test of LarpNeo-CPP-RR via NeoC.exe with automatic cleanup.
param([switch]$CheckOnly, [switch]$NoCardTimes, [int]$ExitAfter = 45, [string]$Label = 'cpp-verify', [ValidateSet('series-x','series-s')][string]$Console = 'series-x')
$ErrorActionPreference = 'Stop'
if ($CheckOnly) {
  Write-Host "Permissions & script path OK: $PSCommandPath"
  exit 0
}
$gameDir = 'C:\Users\Ajaya Koirala\Downloads\LarpNeo-CPP-RR'
$envFile = Join-Path $gameDir 'bin\neo-rr.env'
$capDir  = Join-Path $gameDir "captures\$Label"
$logFile = Join-Path $gameDir 'logs\play.log'
$saveLog = Join-Path $gameDir "logs\play-$Label.log"
New-Item -ItemType Directory -Force -Path $capDir | Out-Null
$orig = [IO.File]::ReadAllText($envFile)
$cardLine = if ($NoCardTimes) { '' } else { "LARP_CARD_TIMES=1`n" }
$block = @"

# >>> CLAUDE TEMP TEST (removed automatically after test)
LARP_HDR=0
LARP_CAPTURE=$capDir
LARP_CAPTURE_WORLD=1
LARP_CAPTURE_WORLD_EVERY=150
${cardLine}LARP_NEO_EXIT_AFTER=$ExitAfter
LARP_INPUT_SCRIPT=C:\Users\Ajaya Koirala\Downloads\larp-neo-rr\rr-project\perf\load-latest.txt
# <<< CLAUDE TEMP TEST
"@
try {
  [IO.File]::WriteAllText($envFile, $orig.TrimEnd() + "`n" + ($block -replace "`r`n","`n"), [Text.UTF8Encoding]::new($false))
  $proc = Start-Process -FilePath (Join-Path $gameDir 'NeoC.exe') -ArgumentList @('--play', "--$Console") -Wait -PassThru
  $ec = $proc.ExitCode
  Write-Host "TEST_EXIT=$ec (Console=$Console)"
} finally {
  [IO.File]::WriteAllText($envFile, $orig, [Text.UTF8Encoding]::new($false))
  $left = (Select-String -Path $envFile -Pattern 'CLAUDE TEMP' -Quiet)
  Write-Host "TEMP_LINES_REMAINING=$left"
  if (Test-Path $logFile) { Copy-Item $logFile $saveLog -Force }
}
