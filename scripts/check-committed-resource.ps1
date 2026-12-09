#Requires -Version 5.1
<#
.SYNOPSIS
    Fail if a committed GPU resource is created outside GpuAllocator.

.DESCRIPTION
    Every committed buffer and texture comes from the GpuAllocator factories
    (GpuAllocator::createCommittedBuffer, GpuAllocator::createCommittedTexture),
    so names, heaps and the enhanced initial layout are decided in one place
    (DE6-163). A direct call to ID3D12Device::CreateCommittedResource (or
    CreateCommittedResource1/2/3), or to the enhanced-barrier helper
    Dark::createCommittedResource, anywhere else bypasses them.

    The only allowed files are Render/GpuAllocator.cpp and
    Render/EnhancedBarrierEmitter.h/.cpp (the helper's declaration and
    definition, which call CreateCommittedResource / CreateCommittedResource3).
    There is no baseline.

    Scans every top-level folder except third_party, content, docs, scripts,
    cmake and build folders. UnitTests is scanned. Sources are read as UTF-8.
    Comments and string literals are stripped first, including block comments
    and raw strings that span lines, so log strings such as
    "CreateCommittedResource water CBV" are not hits. The ( of the call may be
    on the next line.

.EXAMPLE
    .\scripts\check-committed-resource.ps1
.EXAMPLE
    pwsh -File scripts/check-committed-resource.ps1
#>
[CmdletBinding()]
param(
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

$skipDirs = @(
    "third_party", "content", "docs", "scripts", "cmake", "Saves", "out",
    ".git", ".vs", ".vscode", ".github"
)
$allowedFiles = @("Render/GpuAllocator.cpp", "Render/EnhancedBarrierEmitter.cpp", "Render/EnhancedBarrierEmitter.h")

$extensions = @("*.cpp", "*.cxx", "*.cc", "*.c", "*.h", "*.hpp", "*.hh", "*.inl")
$memberPattern = '(?:\.|->)\s*CreateCommittedResource[0-9]*\s*\('
$memberSplitHeadPattern = '(?:\.|->)\s*CreateCommittedResource[0-9]*\s*$'
$helperPattern = '(?<![A-Za-z0-9_])createCommittedResource\s*\('
$helperSplitHeadPattern = '(?<![A-Za-z0-9_])createCommittedResource\s*$'
$splitTailPattern = '^\s*\('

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

$hits = New-Object System.Collections.Generic.List[object]

foreach ($root in $roots) {
    $full = if ([System.IO.Path]::IsPathRooted($root)) { $root } else { Join-Path $RepoRoot $root }
    if (-not (Test-Path -LiteralPath $full)) { continue }

    foreach ($ext in $extensions) {
        Get-ChildItem -Path $full -Recurse -File -Filter $ext -ErrorAction SilentlyContinue |
            ForEach-Object {
                $rel = Get-RepoRelative $_.FullName
                if (Test-BuildPath $rel) { return }
                if ($allowedFiles -contains $rel) { return }
                $lines = @(Get-Content -LiteralPath $_.FullName -Encoding UTF8)
                if ($lines.Count -eq 1 -and $null -eq $lines[0]) { $lines = @() }
                $codeLines = Convert-ToCodeLines $lines
                for ($i = 0; $i -lt $lines.Count; $i++) {
                    $code = $codeLines[$i]
                    $next = ''
                    if (($i + 1) -lt $codeLines.Count) { $next = $codeLines[$i + 1] }
                    $hit = $false
                    if ($code -cmatch $memberPattern -or $code -cmatch $helperPattern) { $hit = $true }
                    if ($code -cmatch $memberSplitHeadPattern -and $next -cmatch $splitTailPattern) { $hit = $true }
                    if ($code -cmatch $helperSplitHeadPattern -and $next -cmatch $splitTailPattern) { $hit = $true }
                    if ($hit) {
                        $line = $lines[$i]
                        if ($null -eq $line) { $line = '' }
                        $hits.Add([pscustomobject]@{ Rel = $rel; Line = ($i + 1); Text = $line.Trim() })
                    }
                }
            }
    }
}

$sorted = @($hits | Sort-Object -Property Rel, Line)

if ($Report) {
    Write-Host ('Allowed files: {0}' -f ($allowedFiles -join ', '))
}

if ($sorted.Count -gt 0) {
    Write-Host ('FAIL: {0} committed resource creation(s) outside GpuAllocator:' -f $sorted.Count)
    foreach ($hit in $sorted) {
        Write-Host ('  {0}:{1}: {2}' -f $hit.Rel, $hit.Line, $hit.Text)
    }
    Write-Host ""
    Write-Host "Buffers: GpuAllocator::createCommittedBuffer. Textures: GpuAllocator::createCommittedTexture (Render/GpuAllocator.h)."
    exit 1
}

Write-Host 'OK: committed-resource check passed.'
exit 0
