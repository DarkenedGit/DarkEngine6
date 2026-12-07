#Requires -Version 5.1
<#
.SYNOPSIS
    Report external content files that are missing from content/.

.DESCRIPTION
    content/external-content.txt lists files the engine loads from folders
    that .gitignore excludes, so a fresh clone does not have them. Each
    listed path is checked under content/. Missing files are printed; the
    engine falls back to placeholders or skips them at run time.

    The script also scans engine sources (*.cpp, *.h, *.inl) and content
    JSON/RML for quoted paths inside the excluded folders. A path that is
    not in the manifest fails, so the manifest stays complete. UnitTests
    and third_party are not scanned.

    Exit code 1 when the manifest is incomplete, or with -Strict when any
    listed file is missing.

.EXAMPLE
    .\scripts\check-content.ps1
.EXAMPLE
    .\scripts\check-content.ps1 -Strict
#>
[CmdletBinding()]
param(
    [switch]$Strict
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$contentDir = Join-Path $root 'content'
$manifestPath = Join-Path $contentDir 'external-content.txt'

if (-not (Test-Path -LiteralPath $manifestPath)) {
    Write-Host "FAIL: $manifestPath not found."
    exit 1
}

$listed = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
foreach ($line in Get-Content -LiteralPath $manifestPath) {
    $t = $line.Trim()
    if ($t.Length -eq 0 -or $t.StartsWith('#')) { continue }
    [void]$listed.Add($t)
}

# Excluded content folders, relative to content/. Keep in step with .gitignore.
$excluded = @()
foreach ($line in Get-Content -LiteralPath (Join-Path $root '.gitignore')) {
    $t = $line.Trim().TrimEnd('/')
    if ($t.StartsWith('content/')) { $excluded += $t.Substring(8) }
}

$missing = @()
foreach ($p in $listed) {
    if (-not (Test-Path -LiteralPath (Join-Path $contentDir $p) -PathType Leaf)) { $missing += $p }
}

$skipDirs = @('third_party', 'UnitTests', 'build', '.git', 'Saves')
$exts = @('.cpp', '.h', '.inl', '.json', '.rml')
$alts = ($excluded | ForEach-Object { [regex]::Escape($_) }) -join '|'
$refRx = [regex]('"(?:content/)?((?:' + $alts + ')/[^"\r\n]+)"')

$unlisted = New-Object 'System.Collections.Generic.SortedSet[string]' ([StringComparer]::Ordinal)
if ($excluded.Count -gt 0) {
    $files = Get-ChildItem -LiteralPath $root -Recurse -File | Where-Object {
        $rel = $_.FullName.Substring($root.Length + 1).Replace('\', '/')
        $top = $rel.Split('/')[0]
        ($exts -contains $_.Extension) -and ($skipDirs -notcontains $top) -and
            -not ($excluded | Where-Object { $rel.StartsWith("content/$_/") })
    }
    foreach ($f in $files) {
        $text = [System.IO.File]::ReadAllText($f.FullName)
        foreach ($m in $refRx.Matches($text)) {
            $p = $m.Groups[1].Value
            if (-not $listed.Contains($p)) {
                [void]$unlisted.Add("$p  (" + $f.FullName.Substring($root.Length + 1).Replace('\', '/') + ")")
            }
        }
    }
}

Write-Host ("External content: {0} listed, {1} missing." -f $listed.Count, $missing.Count)
foreach ($p in ($missing | Sort-Object)) { Write-Host "  missing: content/$p" }

if ($unlisted.Count -gt 0) {
    Write-Host ("FAIL: {0} reference(s) to excluded folders are not in content/external-content.txt:" -f $unlisted.Count)
    foreach ($u in $unlisted) { Write-Host "  $u" }
    exit 1
}
if ($Strict -and $missing.Count -gt 0) {
    Write-Host 'FAIL: external content is missing (-Strict).'
    exit 1
}
Write-Host 'OK: manifest covers every reference.'
exit 0
