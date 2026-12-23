# Thornswood #8428, measuring only; see .github/workflows/measure-8428.yml.
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path out/crash-reporting-test.exe).Path
$keep = (New-Item -ItemType Directory -Force keep).FullName
$work = (New-Item -ItemType Directory -Force work).FullName
$dumps = Join-Path $work 'dumps'
$key = 'HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\crash-reporting-test.exe'

'WER providers on this image:'
logman query providers | Select-String 'error report|WER-|werfault' | ForEach-Object { "  $_" }

# Process, image and thread ends; file names, creates, writes and the status
# each operation ended with; registry opens and reads.
$providers = Join-Path $work 'providers.txt'
@(
  '{22FB2CD6-0E7B-422B-A0C7-2FAD1FD0E716} 0x50 0x5'
  '{EDD08927-9CC4-4E65-B970-C2560FB5C289} 0x1EF0 0x5'
  '{70EB4F03-C1DE-4F73-A051-33D13D5413BD} 0x7F00 0x5'
) | Set-Content $providers -Encoding ascii

function Arm {
  Remove-Item $dumps -Recurse -Force -ErrorAction SilentlyContinue
  $null = New-Item -ItemType Directory -Force $dumps
  $null = New-Item -Force $key
  $null = New-ItemProperty $key DumpFolder -PropertyType ExpandString -Value $dumps
  $null = New-ItemProperty $key DumpType -PropertyType DWord -Value 1
  $null = New-ItemProperty $key DumpCount -PropertyType DWord -Value 2
}

$busy = @()
function Set-Load([bool]$on) {
  $script:busy | ForEach-Object { $_.Kill(); $_.WaitForExit() }
  $script:busy = @()
  if ($on) {
    # What the other tests of the ctest run do beside this one: every
    # processor busy, with new processes and files.
    $script:busy = 1..[Environment]::ProcessorCount | ForEach-Object {
      Start-Process pwsh -PassThru -WindowStyle Hidden -ArgumentList '-NoProfile', '-Command',
        "while (1) { 1..200000 | Out-Null; [IO.File]::WriteAllBytes('$work\load$_.bin', [byte[]]::new(4MB)); cmd /c exit }"
    }
    Start-Sleep 2
  }
}

$rows = [Collections.Generic.List[object]]::new()
$until = (Get-Date).AddMinutes(32)
$n = 0
while ((Get-Date) -lt $until -and @($rows | Where-Object Miss).Count -lt 12) {
  if ($n % 40 -eq 0) { Set-Load (($n / 40) % 2 -eq 1) }
  $n++
  $traced = ($n % 4) -ne 0      # one in four untraced, to see what tracing changes
  $first = ($n % 2) -eq 0       # half with the test's first crash just before
  if ($first) { Arm; $null = Start-Process $exe 'crash-as-node' -PassThru -Wait -NoNewWindow }
  Arm
  $etl = Join-Path $work "$n.etl"
  if ($traced) { $null = logman start m8428 -pf $providers -o $etl -bs 1024 -nb 64 256 -ets }
  $t0 = [DateTime]::UtcNow
  $p = Start-Process $exe 'crash-as-addon' -PassThru -NoNewWindow
  $null = $p.Handle
  $p.WaitForExit()
  $t1 = [DateTime]::UtcNow
  $count = @(Get-ChildItem $dumps -File).Count
  Start-Sleep -Milliseconds 700
  $later = @(Get-ChildItem $dumps -File).Count
  if ($traced) { $null = logman stop m8428 -ets }
  $miss = $count -ne 1
  $row = [pscustomobject]@{ N = $n; Miss = $miss; Later = $later; Load = $busy.Count -gt 0; First = $first
    Traced = $traced; ChildMs = [int]($t1 - $t0).TotalMilliseconds; Pid = $p.Id; Exit = '0x{0:X8}' -f $p.ExitCode; At = $t0.ToString('HH:mm:ss.fff') }
  $rows.Add($row)
  if ($miss) { "MISS $($row | ConvertTo-Json -Compress)" }
  if ($traced) {
    $kept = @(Get-ChildItem $keep -Filter 'pass-*.etl').Count
    if ($miss) { Move-Item $etl (Join-Path $keep "miss-$n-pid$($p.Id).etl") }
    elseif ($kept -lt 2 -or ($busy.Count -and $kept -lt 4)) { Move-Item $etl (Join-Path $keep "pass-$n-pid$($p.Id).etl") }
    else { Remove-Item $etl }
  }
}
Set-Load $false
Remove-Item $key -Force
$rows | Export-Csv (Join-Path $keep 'runs.csv')
"$($rows.Count) crashes, $(@($rows | Where-Object Miss).Count) with no dump"
$rows | Group-Object Load, First, Traced | ForEach-Object {
  '  load,first,traced = {0}: {1} crashes, {2} missed, child {3:n0} ms on average' -f $_.Name, $_.Count,
    @($_.Group | Where-Object Miss).Count, ($_.Group | Measure-Object ChildMs -Average).Average
}
foreach ($etl in Get-ChildItem $keep -Filter *.etl) {
  $csv = [IO.Path]::ChangeExtension($etl.FullName, '.csv')
  $null = tracerpt $etl.FullName -o $csv -of CSV -y
}
wevtutil epl Application (Join-Path $keep 'application.evtx') '/q:*[System[(Provider[@Name="Application Error"] or Provider[@Name="Windows Error Reporting"])]]'
