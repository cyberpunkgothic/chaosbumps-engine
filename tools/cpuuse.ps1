# CPU use of a program over time windows (percent of ONE core), for checking busy-wait loops.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools\cpuuse.ps1 -Exe PATH -Windows "a-b,c-d" [-ExeArgs "..."]
#   -Windows  seconds from the start, e.g. "4-7,12-22": prints the CPU use within each window.
# The program is started by the script and stopped (if still running) after the last window.
param([Parameter(Mandatory)][string]$Exe, [Parameter(Mandatory)][string]$Windows, [string]$ExeArgs = "")
$wins = $Windows.Split(',') | ForEach-Object { $a, $b = $_.Split('-'); [pscustomobject]@{ From = [double]$a; To = [double]$b } }
$p = if ($ExeArgs) { Start-Process -FilePath $Exe -ArgumentList $ExeArgs -PassThru } else { Start-Process -FilePath $Exe -PassThru }
$sw = [Diagnostics.Stopwatch]::StartNew()
foreach ($w in $wins) {
    while ($sw.Elapsed.TotalSeconds -lt $w.From) { Start-Sleep -Milliseconds 20 }
    $p.Refresh(); $c0 = $p.TotalProcessorTime.TotalSeconds; $t0 = $sw.Elapsed.TotalSeconds
    while ($sw.Elapsed.TotalSeconds -lt $w.To) { Start-Sleep -Milliseconds 20 }
    $p.Refresh(); $c1 = $p.TotalProcessorTime.TotalSeconds; $t1 = $sw.Elapsed.TotalSeconds
    "{0,5:N1}-{1,5:N1} s: {2,6:N1} % of a core" -f $w.From, $w.To, (100 * ($c1 - $c0) / ($t1 - $t0))
}
if (-not $p.HasExited) { Stop-Process -Id $p.Id }
