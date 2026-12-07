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
    build). Sources are read as UTF-8. Comments and string literals are
    stripped first, including block comments and raw strings that span
    lines, so // inside a quoted URL is not treated as a comment. A
    no-argument .string() or ->string() is a hit, including when the
    () is on the next line. Save writer methods such as out.string("key",
    ...) and ->string("key", ...) are ignored, as are .generic_string(),
    .u8string(), and .wstring().

    Existing sites belong in scripts/path-string/path-string-baseline.txt.
    Each line is path|trimmed-source-line; a key that occurs N times is
    written N times. A hit that is not in the baseline, or a count that
    grows, fails. A baseline entry that no longer occurs warns.
    -UpdateBaseline rewrites that file, sorted.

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

$Utf8 = New-Object System.Text.UTF8Encoding $false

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
$callPattern = '(?:\.|->)\s*string\s*\(\s*\)'
$splitHeadPattern = '(?:\.|->)\s*string\s*$'
$splitTailPattern = '^\s*\(\s*\)'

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

function Get-RawStringOpen([string]$line, [int]$i) {
    if ($i -gt 0) {
        $prev = $line[$i - 1]
        if ([char]::IsLetterOrDigit($prev) -or $prev -eq [char]'_') {
            return $null
        }
    }
    $m = [regex]::Match($line.Substring($i), '^(?:u8|u|U|L)?R"([^ \t\r\n()\\"]{0,16})\(')
    if (-not $m.Success) { return $null }
    return @{ Length = $m.Length; Delim = $m.Groups[1].Value }
}

function Convert-ToCodeLines([string[]]$lines) {
    $code = New-Object string[] $lines.Count
    $mode = 'normal'
    $rawDelim = ''
    for ($li = 0; $li -lt $lines.Count; $li++) {
        $line = $lines[$li]
        if ($null -eq $line) { $line = '' }
        $sb = New-Object System.Text.StringBuilder
        $i = 0
        $n = $line.Length
        while ($i -lt $n) {
            if ($mode -eq 'block') {
                $end = $line.IndexOf('*/', $i)
                if ($end -ge 0) {
                    [void]$sb.Append((' ' * ($end + 2 - $i)))
                    $i = $end + 2
                    $mode = 'normal'
                }
                else {
                    [void]$sb.Append((' ' * ($n - $i)))
                    $i = $n
                }
                continue
            }
            if ($mode -eq 'raw') {
                $close = ')' + $rawDelim + '"'
                $end = $line.IndexOf($close, $i)
                if ($end -ge 0) {
                    [void]$sb.Append((' ' * ($end + $close.Length - $i)))
                    $i = $end + $close.Length
                    $mode = 'normal'
                    $rawDelim = ''
                }
                else {
                    [void]$sb.Append((' ' * ($n - $i)))
                    $i = $n
                }
                continue
            }

            $c = $line[$i]
            if ($c -eq '/' -and ($i + 1) -lt $n -and $line[$i + 1] -eq '/') {
                [void]$sb.Append((' ' * ($n - $i)))
                $i = $n
                continue
            }
            if ($c -eq '/' -and ($i + 1) -lt $n -and $line[$i + 1] -eq '*') {
                $mode = 'block'
                [void]$sb.Append('  ')
                $i += 2
                continue
            }

            if ($c -eq 'R' -or $c -eq 'u' -or $c -eq 'U' -or $c -eq 'L') {
                $raw = Get-RawStringOpen $line $i
                if ($null -ne $raw) {
                    $mode = 'raw'
                    $rawDelim = $raw.Delim
                    [void]$sb.Append((' ' * $raw.Length))
                    $i += $raw.Length
                    continue
                }
            }

            if ($c -eq '"') {
                $j = $i + 1
                while ($j -lt $n) {
                    if ($line[$j] -eq [char]'\' -and ($j + 1) -lt $n) { $j += 2; continue }
                    if ($line[$j] -eq '"') { $j++; break }
                    $j++
                }
                [void]$sb.Append((' ' * ($j - $i)))
                $i = $j
                continue
            }
            if ($c -eq "'") {
                $j = $i + 1
                while ($j -lt $n) {
                    if ($line[$j] -eq [char]'\' -and ($j + 1) -lt $n) { $j += 2; continue }
                    if ($line[$j] -eq "'") { $j++; break }
                    $j++
                }
                [void]$sb.Append((' ' * ($j - $i)))
                $i = $j
                continue
            }

            [void]$sb.Append($c)
            $i++
        }
        $code[$li] = $sb.ToString()
    }
    return , $code
}

function Read-PathStringBaseline([string]$path) {
    $map = New-Object 'System.Collections.Generic.Dictionary[string,int]' ([StringComparer]::Ordinal)
    if (-not (Test-Path -LiteralPath $path)) { return $map }
    foreach ($raw in [System.IO.File]::ReadAllLines($path, $script:Utf8)) {
        $t = $raw.Trim()
        if (-not $t -or $t.StartsWith('#')) { continue }
        if ($map.ContainsKey($t)) { $map[$t] = $map[$t] + 1 } else { $map[$t] = 1 }
    }
    return $map
}

function Get-PathStringKey([string]$rel, [string]$text) {
    return ('{0}|{1}' -f $rel, $text.Trim())
}

function Test-PathStringCall([string]$code, [string]$nextCode) {
    if ($code -match $script:callPattern) { return $true }
    if ($code -match $script:splitHeadPattern -and $nextCode -match $script:splitTailPattern) { return $true }
    return $false
}

$hits = New-Object System.Collections.Generic.List[object]

foreach ($root in $roots) {
    $full = if ([System.IO.Path]::IsPathRooted($root)) { $root } else { Join-Path $RepoRoot $root }
    if (-not (Test-Path -LiteralPath $full)) { continue }

    foreach ($ext in $extensions) {
        Get-ChildItem -Path $full -Recurse -File -Filter $ext -ErrorAction SilentlyContinue |
            ForEach-Object {
                $rel = Get-RepoRelative $_.FullName
                if (Test-BuildPath $rel) { return }
                $lines = @(Get-Content -LiteralPath $_.FullName -Encoding UTF8)
                if ($lines.Count -eq 1 -and $null -eq $lines[0]) { $lines = @() }
                $codeLines = Convert-ToCodeLines $lines
                for ($i = 0; $i -lt $lines.Count; $i++) {
                    $code = $codeLines[$i]
                    $next = ''
                    if (($i + 1) -lt $codeLines.Count) { $next = $codeLines[$i + 1] }
                    if (Test-PathStringCall $code $next) {
                        $line = $lines[$i]
                        if ($null -eq $line) { $line = '' }
                        $hits.Add([pscustomobject]@{
                                Key  = (Get-PathStringKey $rel $line)
                                Rel  = $rel
                                Line = ($i + 1)
                                Text = $line.Trim()
                            })
                    }
                }
            }
    }
}

$currentCounts = New-Object 'System.Collections.Generic.Dictionary[string,int]' ([StringComparer]::Ordinal)
$hitsByKey = New-Object 'System.Collections.Generic.Dictionary[string,object]' ([StringComparer]::Ordinal)
foreach ($hit in $hits) {
    if (-not $currentCounts.ContainsKey($hit.Key)) {
        $currentCounts[$hit.Key] = 0
        $hitsByKey[$hit.Key] = New-Object System.Collections.Generic.List[object]
    }
    $currentCounts[$hit.Key] = $currentCounts[$hit.Key] + 1
    $hitsByKey[$hit.Key].Add($hit)
}

$currentKeys = New-Object System.Collections.Generic.List[string]
$keyNames = New-Object System.Collections.Generic.List[string]
foreach ($key in $currentCounts.Keys) { $keyNames.Add($key) }
$keyNames.Sort([StringComparer]::Ordinal)
foreach ($key in $keyNames) {
    $n = $currentCounts[$key]
    for ($i = 0; $i -lt $n; $i++) { $currentKeys.Add($key) }
}

$baseline = Read-PathStringBaseline $baselinePath

if ($UpdateBaseline) {
    $dir = Split-Path -Parent $baselinePath
    if (-not (Test-Path -LiteralPath $dir)) {
        New-Item -ItemType Directory -Path $dir | Out-Null
    }
    if ($currentKeys.Count -eq 0) {
        [System.IO.File]::WriteAllText($baselinePath, '', $script:Utf8)
    }
    else {
        [System.IO.File]::WriteAllLines($baselinePath, $currentKeys.ToArray(), $script:Utf8)
    }
    $baseline = Read-PathStringBaseline $baselinePath
}

$newHits = New-Object System.Collections.Generic.List[string]
foreach ($key in $keyNames) {
    $allowed = 0
    if ($baseline.ContainsKey($key)) { $allowed = $baseline[$key] }
    $have = $currentCounts[$key]
    if ($have -gt $allowed) {
        $list = $hitsByKey[$key]
        for ($i = $allowed; $i -lt $have; $i++) {
            $hit = $list[$i]
            $extra = ''
            if ($allowed -gt 0) { $extra = (' ({0} uses, {1} allowed)' -f $have, $allowed) }
            $newHits.Add(('{0}:{1}: {2}{3}' -f $hit.Rel, $hit.Line, $hit.Text, $extra))
        }
    }
}
$newHits.Sort([StringComparer]::Ordinal)

$stale = 0
$baseKeys = New-Object System.Collections.Generic.List[string]
foreach ($key in $baseline.Keys) { $baseKeys.Add($key) }
$baseKeys.Sort([StringComparer]::Ordinal)
foreach ($key in $baseKeys) {
    $have = 0
    if ($currentCounts.ContainsKey($key)) { $have = $currentCounts[$key] }
    $allowed = $baseline[$key]
    if ($have -lt $allowed) {
        if ($have -eq 0) {
            Write-Host "WARN baseline entry no longer occurs: $key"
        }
        else {
            Write-Host ("WARN baseline entry no longer occurs: {0} ({1} allowed, {2} remain)" -f $key, $allowed, $have)
        }
        $stale++
    }
}

if ($Report) {
    Write-Host ('Current sites ({0}):' -f $hits.Count)
    foreach ($hit in $hits) {
        Write-Host ('  {0}:{1}: {2}' -f $hit.Rel, $hit.Line, $hit.Text)
    }
}

$baselineCount = 0
foreach ($key in $baseline.Keys) { $baselineCount += $baseline[$key] }
Write-Host ('Baseline: {0}' -f $baselineCount)

if ($UpdateBaseline) {
    Write-Host ('Updated {0} ({1})' -f ($baselinePath.Replace('\', '/')), $baselineCount)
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
