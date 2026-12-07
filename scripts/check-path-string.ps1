#Requires -Version 5.1
<#
.SYNOPSIS
    Fail if a new std::filesystem::path::string() call is added.

.DESCRIPTION
    path::string() on Windows converts through the ANSI code page and is
    lossy; a character outside that page throws std::system_error, which
    ends the process because exceptions are off. New path text uses
    pathUtf8 (Core/PathText.h). Stored text is read with pathFromText.
    Old keys use pathLegacyText.

    Scans the same trees as check-no-exceptions.ps1 (engine, Sandbox,
    and Editor; not UnitTests, third_party, docs, scripts, content, or
    build). Comments and string literals are stripped first. Only a
    no-argument .string() call is a hit, so Save writer methods such as
    out.string("key", ...) are ignored. .generic_string() is not a hit.

    Existing sites belong in scripts/path-string/path-string-baseline.txt.
    A hit that is not in the baseline fails. A baseline entry that no
    longer occurs warns. -UpdateBaseline rewrites that file, sorted,
    one path|stripped-line per line.

.EXAMPLE
    .\scripts\check-path-string.ps1
.EXAMPLE
    .\scripts\check-path-string.ps1 -UpdateBaseline
.EXAMPLE
    pwsh -File scripts/check-path-string.ps1
#>
[CmdletBinding()]
param(
    [switch]$UpdateBaseline,
    [switch]$Report,
    [string[]]$Path
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$RootFull = [System.IO.Path]::GetFullPath($RepoRoot)
$sep = [System.IO.Path]::DirectorySeparatorChar
if (-not ($RootFull.EndsWith($sep) -or $RootFull.EndsWith([System.IO.Path]::AltDirectorySeparatorChar))) {
    $RootFull = $RootFull + $sep
}

if ($UpdateBaseline -and $Path -and $Path.Count -gt 0) {
    Write-Host "-UpdateBaseline replaces the whole baseline. Run it without -Path."
    exit 1
}

$skipDirs = @(
    "third_party", "content", "docs", "scripts", "cmake", "Saves", "out", "UnitTests",
    ".git", ".vs", ".vscode", ".github"
)

$extensions = @("*.cpp", "*.cxx", "*.cc", "*.c", "*.h", "*.hpp", "*.hh", "*.inl")
$baselinePath = Join-Path $PSScriptRoot "path-string/path-string-baseline.txt"
$pattern = '\.\s*string\s*\(\s*\)'

$roots = if ($Path -and $Path.Count -gt 0) {
    $Path
}
else {
    @(Get-ChildItem -Path $RepoRoot -Directory | Where-Object {
            ($skipDirs -notcontains $_.Name) -and ($_.Name -notlike "build*")
        } | ForEach-Object { $_.Name })
}

function Get-RepoRelative([string]$fullName) {
    $full = [System.IO.Path]::GetFullPath($fullName)
    if ($full.Length -ge $script:RootFull.Length -and $full.Substring(0, $script:RootFull.Length) -eq $script:RootFull) {
        return $full.Substring($script:RootFull.Length).Replace('\', '/')
    }
    return $full.TrimStart('\', '/').Replace('\', '/')
}

function Test-BuildPath([string]$rel) {
    foreach ($part in $rel.Split('/')) {
        if ($part -eq '_deps' -or $part.StartsWith('build')) { return $true }
    }
    return $false
}

function Read-PathStringBaseline([string]$path) {
    $set = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
    if (-not (Test-Path -LiteralPath $path)) { return $set }
    foreach ($raw in [System.IO.File]::ReadAllLines($path)) {
        $t = $raw.Trim()
        if (-not $t -or $t.StartsWith('#')) { continue }
        [void]$set.Add($t)
    }
    return $set
}

function Get-PathStringKey([string]$rel, [string]$text) {
    return ('{0}|{1}' -f $rel, $text.Trim())
}

$hits = New-Object System.Collections.Generic.List[object]
$hitKeys = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)

foreach ($root in $roots) {
    $full = if ([System.IO.Path]::IsPathRooted($root)) { $root } else { Join-Path $RepoRoot $root }
    if (-not (Test-Path -LiteralPath $full)) { continue }

    foreach ($ext in $extensions) {
        Get-ChildItem -Path $full -Recurse -File -Filter $ext -ErrorAction SilentlyContinue |
            ForEach-Object {
                $rel = Get-RepoRelative $_.FullName
                if (Test-BuildPath $rel) { return }
                $lines = Get-Content -LiteralPath $_.FullName
                for ($i = 0; $i -lt $lines.Count; $i++) {
                    $line = $lines[$i]
                    if ($line -match '^\s*//') { continue }
                    $code = $line
                    $code = [regex]::Replace($code, '/\*.*?\*/', ' ')
                    $code = [regex]::Replace($code, '//.*$', '')
                    $code = [regex]::Replace($code, '"(?:\\.|[^"\\])*"', '""')
                    $code = [regex]::Replace($code, "'(?:\\.|[^'\\])*'", "''")
                    if ($code -match $pattern) {
                        $key = Get-PathStringKey $rel $line
                        if ($hitKeys.Add($key)) {
                            $hits.Add([pscustomobject]@{
                                    Key  = $key
                                    Rel  = $rel
                                    Line = ($i + 1)
                                    Text = $line.Trim()
                                })
                        }
                    }
                }
            }
    }
}

$currentKeys = New-Object System.Collections.Generic.List[string]
foreach ($hit in $hits) { $currentKeys.Add($hit.Key) }
$currentKeys.Sort([StringComparer]::Ordinal)

$baseline = Read-PathStringBaseline $baselinePath

if ($UpdateBaseline) {
    $utf8 = New-Object System.Text.UTF8Encoding $false
    $dir = Split-Path -Parent $baselinePath
    if (-not (Test-Path -LiteralPath $dir)) {
        New-Item -ItemType Directory -Path $dir | Out-Null
    }
    if ($currentKeys.Count -eq 0) {
        [System.IO.File]::WriteAllText($baselinePath, '', $utf8)
    }
    else {
        [System.IO.File]::WriteAllLines($baselinePath, $currentKeys.ToArray(), $utf8)
    }
    $baseline = Read-PathStringBaseline $baselinePath
}

$newHits = New-Object System.Collections.Generic.List[string]
foreach ($hit in $hits) {
    if (-not $baseline.Contains($hit.Key)) {
        $newHits.Add(('{0}:{1}: {2}' -f $hit.Rel, $hit.Line, $hit.Text))
    }
}
$newHits.Sort([StringComparer]::Ordinal)

$stale = 0
foreach ($old in $baseline) {
    if (-not $hitKeys.Contains($old)) {
        Write-Host "WARN baseline entry no longer occurs: $old"
        $stale++
    }
}

if ($Report) {
    Write-Host ('Current sites ({0}):' -f $hits.Count)
    foreach ($hit in $hits) {
        Write-Host ('  {0}:{1}: {2}' -f $hit.Rel, $hit.Line, $hit.Text)
    }
}

Write-Host ('Baseline: {0}' -f $baseline.Count)

if ($UpdateBaseline) {
    Write-Host ('Updated {0} ({1})' -f ($baselinePath.Replace('\', '/')), $baseline.Count)
}

if ($newHits.Count -gt 0) {
    Write-Host ('FAIL: {0} new path::string() site(s):' -f $newHits.Count)
    foreach ($line in $newHits) { Write-Host "  $line" }
    Write-Host ""
    Write-Host "On Windows, path::string() is lossy ANSI and can end the process. Use pathUtf8, pathFromText, or pathLegacyText (Core/PathText.h)."
    if ($stale -gt 0) {
        Write-Host ('WARN: {0} baseline entry(s) no longer occur.' -f $stale)
    }
    exit 1
}

if ($stale -gt 0) {
    Write-Host ('WARN: {0} baseline entry(s) no longer occur.' -f $stale)
}
Write-Host 'OK: path::string() check passed.'
exit 0
