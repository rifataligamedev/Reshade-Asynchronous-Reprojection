[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateScript({ Test-Path -LiteralPath $_ -PathType Leaf })]
    [string]$PresentMonPath,

    [ValidateRange(5, 300)]
    [int]$DurationSeconds = 30,

    [string]$ProcessName = "FrameWarpPresenter.exe",

    [string]$OutputDirectory = ".\presentation-diagnostics",

    [switch]$RestartAsAdmin
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$presentMon = (Resolve-Path -LiteralPath $PresentMonPath).Path
if ([IO.Path]::GetExtension($presentMon) -ine ".exe") {
    throw "PresentMonPath must point to PresentMon's .exe."
}

$processBaseName = [IO.Path]::GetFileNameWithoutExtension($ProcessName)
$target = Get-Process -Name $processBaseName -ErrorAction SilentlyContinue
if (-not $target) {
    throw "$ProcessName is not running. Start the game and its XPAR presenter, then run this script again."
}

if (-not (Test-Path -LiteralPath $OutputDirectory)) {
    New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
}
$resolvedOutput = (Resolve-Path -LiteralPath $OutputDirectory).Path
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$csvPath = Join-Path $resolvedOutput "FrameWarp-presentation-$stamp.csv"
$reportPath = Join-Path $resolvedOutput "FrameWarp-presentation-$stamp.txt"

$arguments = @(
    "--process_name", $ProcessName,
    "--timed", "$DurationSeconds",
    "--output_file", $csvPath,
    "--qpc_time",
    "--write_display_metadata",
    "--no_console_stats",
    "--terminate_after_timed"
)
if ($RestartAsAdmin) {
    $arguments += "--restart_as_admin"
}

Write-Host "Capturing $ProcessName for $DurationSeconds seconds..."
Write-Host "Keep the game visible and reproduce the smoothness issue during the capture."
Write-Host "CSV: $csvPath"

& $presentMon @arguments
$presentMonExitCode = $LASTEXITCODE
if ($presentMonExitCode -ne 0) {
    throw "PresentMon exited with code $presentMonExitCode. Try running PowerShell as Administrator and repeat with -RestartAsAdmin."
}
if (-not (Test-Path -LiteralPath $csvPath -PathType Leaf)) {
    throw "PresentMon completed but did not create the expected CSV: $csvPath"
}

$rows = @(Import-Csv -LiteralPath $csvPath)
if ($rows.Count -eq 0) {
    throw "The capture contains no present events for $ProcessName. Check that the presenter stayed running during the capture."
}

$applicationColumn = $rows[0].PSObject.Properties["Application"]
if ($applicationColumn) {
    $rows = @($rows | Where-Object { $_.Application -ieq $ProcessName })
}
if ($rows.Count -eq 0) {
    throw "The CSV has no rows for $ProcessName."
}

function Get-NumericColumn {
    param(
        [object[]]$InputRows,
        [string]$Column
    )

    $values = New-Object 'System.Collections.Generic.List[double]'
    foreach ($row in $InputRows) {
        $property = $row.PSObject.Properties[$Column]
        if (-not $property -or $null -eq $property.Value) { continue }

        $number = 0.0
        $valueText = [string]$property.Value
        if ([double]::TryParse(
            $valueText,
            [Globalization.NumberStyles]::Float,
            [Globalization.CultureInfo]::InvariantCulture,
            [ref]$number
        )) {
            if (-not [double]::IsNaN($number) -and -not [double]::IsInfinity($number)) {
                $values.Add($number)
            }
        }
    }
    return ,$values.ToArray()
}

function Get-Percentile {
    param(
        [double[]]$Values,
        [double]$Percentile
    )

    if (-not $Values -or $Values.Count -eq 0) { return $null }
    $sorted = @($Values | Sort-Object)
    $index = [Math]::Max(0, [Math]::Min($sorted.Count - 1, [Math]::Ceiling($Percentile * $sorted.Count) - 1))
    return [double]$sorted[$index]
}

$modeCounts = @{}
$modeColumn = $rows[0].PSObject.Properties["PresentMode"]
if ($modeColumn) {
    foreach ($row in $rows) {
        $mode = [string]$row.PresentMode
        if ([string]::IsNullOrWhiteSpace($mode)) { $mode = "(unknown)" }
        if (-not $modeCounts.ContainsKey($mode)) { $modeCounts[$mode] = 0 }
        $modeCounts[$mode]++
    }
}

$modeSummary = @(
    foreach ($entry in ($modeCounts.GetEnumerator() | Sort-Object -Property Value -Descending)) {
        [PSCustomObject]@{
            Mode = $entry.Key
            Frames = [int]$entry.Value
            SharePercent = [Math]::Round(100.0 * $entry.Value / $rows.Count, 1)
        }
    }
)

$metrics = @(
    @{ Name = "MsBetweenPresents"; Label = "Present interval"; },
    @{ Name = "MsUntilDisplayed"; Label = "Present-to-display"; },
    @{ Name = "MsInPresentAPI"; Label = "Time inside Present"; },
    @{ Name = "MsGPUTime"; Label = "GPU time"; },
    @{ Name = "MsAnimationError"; Label = "Animation error"; }
)
$metricSummary = @()
foreach ($metric in $metrics) {
    $values = Get-NumericColumn -InputRows $rows -Column $metric.Name
    if ($values.Count -eq 0) { continue }
    $metricSummary += [PSCustomObject]@{
        Metric = $metric.Label
        Samples = $values.Count
        P50_ms = [Math]::Round((Get-Percentile -Values $values -Percentile 0.50), 3)
        P95_ms = [Math]::Round((Get-Percentile -Values $values -Percentile 0.95), 3)
        P99_ms = [Math]::Round((Get-Percentile -Values $values -Percentile 0.99), 3)
        Max_ms = [Math]::Round((Get-Percentile -Values $values -Percentile 1.00), 3)
    }
}

$hardwareFrames = 0
foreach ($entry in $modeSummary) {
    if ($entry.Mode -match "^Hardware: Independent Flip$|^Hardware Composed: Independent Flip$|^Hardware: Legacy Flip$") {
        $hardwareFrames += $entry.Frames
    }
}
$composedFrames = 0
foreach ($entry in $modeSummary) {
    if ($entry.Mode -match "^Composed: Flip$|^Composed: Copy") {
        $composedFrames += $entry.Frames
    }
}

$interpretation = if ($modeSummary.Count -eq 0) {
    "PresentMode was not present in the CSV. Keep the raw capture; the presentation path could not be classified."
} elseif ($composedFrames -gt ($rows.Count * 0.5)) {
    "Most frames were DWM-composed. A direct-presentation experiment may be worthwhile, but it requires a D3D12/D3D11 interop design that preserves XPAR's click-through overlay."
} elseif ($hardwareFrames -gt ($rows.Count * 0.5)) {
    "Most frames already used a hardware presentation mode. A swap-chain rewrite is unlikely to be the first large smoothness win; investigate GPU contention and frame scheduling instead."
} else {
    "Presentation modes were mixed. Check the mode shares and repeat the capture while the game is in the foreground with a steady workload."
}

$report = New-Object 'System.Collections.Generic.List[string]'
$report.Add("XPAR presentation-path capture")
$report.Add("Date: $(Get-Date -Format o)")
$report.Add("Process: $ProcessName")
$report.Add("Duration requested: $DurationSeconds seconds")
$report.Add("Present events: $($rows.Count)")
$report.Add("")
$report.Add("Presentation modes:")
if ($modeSummary.Count -eq 0) {
    $report.Add("  PresentMode column unavailable")
} else {
    foreach ($entry in $modeSummary) {
        $report.Add(("  {0}: {1} frames ({2}%)" -f $entry.Mode, $entry.Frames, $entry.SharePercent))
    }
}
$report.Add("")
$report.Add("Timing percentiles (milliseconds):")
foreach ($metric in $metricSummary) {
    $report.Add(("  {0}: P50 {1}, P95 {2}, P99 {3}, max {4} (n={5})" -f $metric.Metric, $metric.P50_ms, $metric.P95_ms, $metric.P99_ms, $metric.Max_ms, $metric.Samples))
}
$report.Add("")
$report.Add("Interpretation:")
$report.Add("  $interpretation")
$report.Add("")
$report.Add("Raw CSV: $csvPath")
$report.Add("PresentMon exit code: $presentMonExitCode")

$report | Set-Content -LiteralPath $reportPath -Encoding UTF8
Write-Host ""
Write-Host ($report -join [Environment]::NewLine)
Write-Host ""
Write-Host "Report saved: $reportPath"
