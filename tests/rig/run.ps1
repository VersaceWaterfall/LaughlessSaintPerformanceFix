# run.ps1 - one test run in a COPY of the game: puts the rig DLL there, runs a script, collects the results in runs\<Tag>.
# Preparation: see HOWTO.md. It never touches an installed game or your real saves: the test copy gets its own save folder.
#   pwsh -File tests\rig\run.ps1 -Tag first -Script route -GameDir D:\LaughlessTest -Saves D:\LaughlessTestSaves
param([Parameter(Mandatory)][string]$Tag, [Parameter(Mandatory)][string]$Script, [string]$GameDir=$env:LPF_TESTGAME, [string]$Saves=$env:LPF_TESTSAVES,
      [string]$Dll='', [string]$Ini='', [int]$Seconds=200, [switch]$Windowed, [string]$Size='1280x720', [string]$GameArgs='', [switch]$KeepSaved)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..\..").Path; $exeName='The_Holy_Fool-Win64-Shipping'
if (-not $GameDir -or -not $Saves) { 'Set -GameDir (the test copy of the game) and -Saves (a folder with a copy of SaveGames and Config), or LPF_TESTGAME and LPF_TESTSAVES.'; exit 2 }
if (-not (Test-Path $Saves)) { "No folder $Saves"; exit 2 }
$win=Join-Path $GameDir 'The_Holy_Fool\Binaries\Win64'
if (-not (Test-Path "$win\$exeName.exe")) { "No $exeName.exe in $win"; exit 2 }
$win=(Resolve-Path $win).Path
if ($win -match '\\steamapps\\') { 'This is the installed game. The rig replaces version.dll and must only be used in a copy outside of Steam''s folders.'; exit 2 }
if (-not $Dll) { $Dll="$PSScriptRoot\out\version.dll" }; if (-not $Ini) { $Ini="$root\src\LaughlessPerfFix.ini" }
if (-not (Test-Path $Script)) { $Script="$PSScriptRoot\scripts\$Script.txt" }
foreach ($f in $Dll,$Ini,$Script) { if (-not (Test-Path $f)) { "No file $f"; exit 2 } }
$out="$root\runs\$Tag"; $saved="$env:LOCALAPPDATA\The_Holy_Fool\Saved__LPFTest"   # the folder that -saveddirsuffix=_LPFTest makes

$m=New-Object System.Threading.Mutex($false,'LPF_GAME_LOCK'); $own=$false   # one run at a time
try { $own=$m.WaitOne(540000) } catch [System.Threading.AbandonedMutexException] { $own=$true }
if (-not $own) { 'BUSY: another run still has the game. NOT STARTED.'; exit 75 }
try {
  for ($i=0; $i -lt 100 -and (Get-Process -Name $exeName -ErrorAction Ignore | Where-Object { $_.Path -like "$win\*" }); $i++) { Start-Sleep -Milliseconds 250 }
  if (Get-Process -Name $exeName -ErrorAction Ignore) { 'STOP: the game is already running. NOT STARTED.'; exit 76 }
  New-Item -ItemType Directory -Force $out | Out-Null
  Copy-Item $Script "$out\script.txt"
  Remove-Item "$win\version.dll","$win\LaughlessPerfFix.ini","$win\LaughlessPerfFix.log" -ErrorAction Ignore
  Copy-Item $Dll "$win\version.dll"; Copy-Item $Ini "$win\LaughlessPerfFix.ini"
  if (-not $KeepSaved) { if (Test-Path $saved) { Remove-Item $saved -Recurse -Force }; Copy-Item $Saves $saved -Recurse }
  $gus="$saved\Config\Windows\GameUserSettings.ini"
  if (-not $Windowed -and (Test-Path $gus)) {   # borderless fullscreen, as when playing
    (Get-Content $gus) -replace '^(FullscreenMode|LastConfirmedFullscreenMode|PreferredFullscreenMode)=.*','$1=1' | Set-Content $gus
  }
  $env:LPF_OUT=$out; $env:LPF_SCRIPT="$out\script.txt"
  $a=@('The_Holy_Fool','-saveddirsuffix=_LPFTest'); if ($Windowed) { $x,$y=$Size -split 'x'; $a+='-windowed',"-ResX=$x","-ResY=$y" }; if ($GameArgs) { $a+=($GameArgs -split ' ') }
  $t=Get-Date; $p=Start-Process "$win\$exeName.exe" -ArgumentList $a -WorkingDirectory $win -PassThru; $null=$p.Handle
  while (((Get-Date)-$t).TotalSeconds -lt $Seconds -and -not $p.HasExited) { Start-Sleep -Milliseconds 100 }
  if (-not $p.HasExited) { "time limit ($Seconds s): stopping it"; Stop-Process -Id $p.Id -Force; $p.WaitForExit(5000) | Out-Null } else { "ended by itself, exit code $($p.ExitCode)" }
  "ran $([int]((Get-Date)-$t).TotalSeconds) s, results in $out"
  Copy-Item "$win\LaughlessPerfFix.log" $out -ErrorAction Ignore
  $crash=Get-ChildItem "$saved\Crashes" -Directory -ErrorAction Ignore
  if ($crash) { "CRASHED: $(@($crash).Count) report(s)"; Copy-Item "$saved\Crashes" $out -Recurse -Force }
} finally { $m.ReleaseMutex() }
