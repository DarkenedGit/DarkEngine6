#Requires -Version 5.1
<#
.SYNOPSIS
    Fail if a new include breaks the editor/engine layering rules.

.DESCRIPTION
    Scans the same trees as check-no-exceptions.ps1. Comments are stripped
    before #include lines are read. The including file and the included
    file are looked up in scripts/layering/classification.csv. The first
    matching glob wins. Patterns use forward slashes. * does not cross /.

    Quoted includes resolve against the repo root, then the including
    file's directory. Unresolved quoted includes and angle-bracket
    includes are third-party or system headers. They are counted, not
    classified.

    Existing violations belong in scripts/layering/layering-baseline.txt.
    A hit that is not in the baseline fails. A baseline entry that no
    longer occurs warns. -UpdateBaseline rewrites that file, sorted,
    one rule|includer|included per line.

    CMake: DarkEngine and UnitTests must not link imgui_editor. Only the
    imgui_editor target may compile imgui sources. DarkUi is the only
    target that compiles Ui/*.cpp or DE_UI_SOURCES. DarkEngine,
    DarkEditorCore, and UnitTests must not link DarkUi.

.EXAMPLE
    .\scripts\check-layering.ps1
.EXAMPLE
    .\scripts\check-layering.ps1 -UpdateBaseline
.EXAMPLE
    .\scripts\check-layering.ps1 -Report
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
$RootPrefix = [System.IO.Path]::GetFullPath($RepoRoot)
if (-not $RootPrefix.EndsWith('\')) { $RootPrefix = $RootPrefix + '\' }

if ($UpdateBaseline -and $Path -and $Path.Count -gt 0) {
    Write-Host "-UpdateBaseline replaces the whole baseline. Run it without -Path."
    exit 1
}

$skipDirs = @(
    "third_party", "content", "docs", "scripts", "cmake", "Saves", "out", "UnitTests",
    ".git", ".vs", ".vscode", ".github"
)

$extensions = @("*.cpp", "*.cxx", "*.cc", "*.c", "*.h", "*.hpp", "*.hh", "*.inl")
$csvPath = Join-Path $PSScriptRoot "layering\classification.csv"
$baselinePath = Join-Path $PSScriptRoot "layering\layering-baseline.txt"

if (-not (Test-Path -LiteralPath $csvPath)) {
    Write-Host "FAIL: missing $csvPath"
    exit 1
}

$roots = if ($Path -and $Path.Count -gt 0) {
    $Path
}
else {
    @(Get-ChildItem -Path $RepoRoot -Directory | Where-Object {
            ($skipDirs -notcontains $_.Name) -and ($_.Name -notlike "build*")
        } | ForEach-Object { $_.Name })
}

function Convert-LayerGlob([string]$pattern) {
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.Append('^')
    for ($i = 0; $i -lt $pattern.Length; $i++) {
        $c = $pattern[$i]
        if ($c -eq '*' -and ($i + 1) -lt $pattern.Length -and $pattern[$i + 1] -eq '*') {
            [void]$sb.Append('.*')
            $i++
            continue
        }
        if ($c -eq '*') { [void]$sb.Append('[^/]*'); continue }
        if ($c -eq '?') { [void]$sb.Append('[^/]'); continue }
        [void]$sb.Append([regex]::Escape([string]$c))
    }
    [void]$sb.Append('$')
    return New-Object System.Text.RegularExpressions.Regex (
        $sb.ToString(),
        [System.Text.RegularExpressions.RegexOptions]::CultureInvariant)
}

$rules = New-Object System.Collections.Generic.List[object]
foreach ($raw in [System.IO.File]::ReadAllLines($csvPath)) {
    $t = $raw.Trim()
    if (-not $t -or $t.StartsWith('#')) { continue }
    if ($t.StartsWith('pattern,')) { continue }
    $c1 = $t.IndexOf(',')
    if ($c1 -lt 1) { continue }
    $c2 = $t.IndexOf(',', $c1 + 1)
    if ($c2 -lt 0) { $c2 = $t.Length }
    $glob = $t.Substring(0, $c1).Trim()
    $tag = $t.Substring($c1 + 1, $c2 - $c1 - 1).Trim()
    if (-not $glob -or -not $tag) { continue }
    $rules.Add([pscustomobject]@{
            Tag   = $tag
            Regex = (Convert-LayerGlob $glob)
        })
}
if ($rules.Count -lt 1) {
    Write-Host "FAIL: no classification rules in $csvPath"
    exit 1
}

$tagCache = @{}
function Get-LayerTag([string]$rel) {
    if ($script:tagCache.ContainsKey($rel)) { return $script:tagCache[$rel] }
    $found = ''
    foreach ($rule in $script:rules) {
        if ($rule.Regex.IsMatch($rel)) { $found = $rule.Tag; break }
    }
    $script:tagCache[$rel] = $found
    return $found
}

function Test-Under([string]$rel, [string[]]$names) {
    if (-not $rel) { return $false }
    foreach ($name in $names) {
        if ($rel.StartsWith($name + '/', [StringComparison]::Ordinal)) { return $true }
    }
    return $false
}

function Get-RepoRelative([string]$full) {
    $full = [System.IO.Path]::GetFullPath($full)
    if (-not $full.StartsWith($script:RootPrefix, [StringComparison]::OrdinalIgnoreCase)) { return $null }
    return (($full.Substring($script:RootPrefix.Length)) -replace '\\', '/')
}

function Normalize-IncludeSpec([string]$spec) {
    $n = ($spec -replace '\\', '/').Trim()
    while ($n.StartsWith('./')) { $n = $n.Substring(2) }
    return $n
}

function Get-HeaderLeaf([string]$spec) {
    $n = Normalize-IncludeSpec $spec
    $slash = $n.LastIndexOf('/')
    if ($slash -ge 0) { return $n.Substring($slash + 1) }
    return $n
}

function Test-ImGuiLeaf([string]$leaf) {
    return $leaf.StartsWith('imgui', [StringComparison]::Ordinal) -and $leaf.EndsWith('.h', [StringComparison]::Ordinal)
}

function Resolve-RepoInclude([string]$fromRel, [string]$spec) {
    $norm = Normalize-IncludeSpec $spec
    if (-not $norm -or $norm.StartsWith('/')) { return $null }
    $specWin = $norm -replace '/', '\'
    $fromFull = Join-Path $script:RepoRoot ($fromRel -replace '/', '\')
    $fromDir = [System.IO.Path]::GetDirectoryName($fromFull)
    $candidates = @(
        (Join-Path $script:RepoRoot $specWin),
        (Join-Path $fromDir $specWin)
    )
    foreach ($cand in $candidates) {
        try { $full = [System.IO.Path]::GetFullPath($cand) }
        catch { continue }
        if (-not $full.StartsWith($script:RootPrefix, [StringComparison]::OrdinalIgnoreCase)) { continue }
        if (-not [System.IO.File]::Exists($full)) { continue }
        return (Get-RepoRelative $full)
    }
    return $null
}

$violationKeys = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
$unresolvedQuoted = 0
$unresolvedAngle = 0
$inBlock = $false

function Add-LayerViolation([string]$rule, [string]$includer, [string]$included) {
    $key = '{0}|{1}|{2}' -f $rule, $includer, $included
    [void]$script:violationKeys.Add($key)
}

function Format-LayerKey([string]$key) {
    $p1 = $key.IndexOf('|')
    $p2 = if ($p1 -ge 0) { $key.IndexOf('|', $p1 + 1) } else { -1 }
    if ($p1 -lt 1 -or $p2 -lt 0) { return $key }
    $rule = $key.Substring(0, $p1)
    $includer = $key.Substring($p1 + 1, $p2 - $p1 - 1)
    $included = $key.Substring($p2 + 1)
    return ('{0} {1} -> {2}' -f $rule, $includer, $included)
}

$imguiAllowFiles = @{
    'Media/MovieHud.h'  = $true
    'Play/DialogueHud.h' = $true
    'Play/LootHud.h'    = $true
    'Play/MotiveHud.h'  = $true
    'Play/CombatHud.h'  = $true
}
$imguiAllowRoots = @('Editor', 'EditorCore', 'EditorUi', 'Ui', 'Sandbox', 'Sandbox2DEditor', 'VisualDebugger')
$editorTrees = @('Editor', 'EditorCore', 'EditorUi')
$r1Allow = @('Editor', 'EditorCore', 'EditorUi', 'UnitTests', 'Sandbox2DEditor')
$badEditorRoots = @('Sandbox', 'Sandbox2D', 'Games')
$badEditorTags = @('CR', 'CR?', 'CW', 'E+CR', 'EA')

function Test-LayerEdge([string]$fromRel, [string]$spec, [bool]$angle) {
    $leaf = Get-HeaderLeaf $spec
    $isImgui = Test-ImGuiLeaf $leaf
    $resolved = $null
    if ($angle) {
        $script:unresolvedAngle++
    }
    else {
        $resolved = Resolve-RepoInclude $fromRel $spec
        if (-not $resolved) { $script:unresolvedQuoted++ }
    }

    $pathForPrefix = $resolved
    if (-not $pathForPrefix) {
        $specPath = Normalize-IncludeSpec $spec
        if ($specPath -and $specPath.IndexOf('..') -lt 0 -and $specPath.IndexOf(':') -lt 0) {
            $pathForPrefix = $specPath
        }
    }

    $fromTag = Get-LayerTag $fromRel
    $incTag = ''
    if ($resolved) { $incTag = Get-LayerTag $resolved }
    $shown = if ($resolved) { $resolved } elseif ($pathForPrefix) { $pathForPrefix } else { $leaf }

    if ($pathForPrefix -and (Test-Under $pathForPrefix $script:editorTrees) -and -not (Test-Under $fromRel $script:r1Allow)) {
        Add-LayerViolation 'R1' $fromRel $shown
    }

    if ((Test-Under $fromRel @('EditorCore', 'EditorUi'))) {
        $badRoot = $pathForPrefix -and (Test-Under $pathForPrefix $script:badEditorRoots)
        $badTag = $incTag -and ($script:badEditorTags -contains $incTag)
        # EditorUi may include its own EA headers. Other EA tags and bad roots stay R2.
        if ($badTag -and $incTag -eq 'EA' -and (Test-Under $fromRel @('EditorUi')) -and $resolved -and (Test-Under $resolved @('EditorUi'))) {
            $badTag = $false
        }
        if ($badRoot -or $badTag) {
            Add-LayerViolation 'R2' $fromRel $shown
        }
    }

    if ((Test-Under $fromRel @('EditorCore')) -and $leaf -eq 'imgui.h') {
        Add-LayerViolation 'R2b' $fromRel 'imgui.h'
    }

    if (($fromTag -eq 'E' -or $fromTag -eq 'GG') -and $pathForPrefix -and (Test-Under $pathForPrefix @('Editor', 'EditorCore', 'EditorUi', 'Games'))) {
        Add-LayerViolation 'R3' $fromRel $shown
    }

    if (($fromTag -eq 'E' -or $fromTag -eq 'GG') -and ($incTag -eq 'CR' -or $incTag -eq 'CR?')) {
        Add-LayerViolation 'R4' $fromRel $resolved
    }

    if ($isImgui) {
        # EditorCore/ is on the R5 allowlist. R2b is the imgui.h carve-out.
        $allowed = (Test-Under $fromRel $script:imguiAllowRoots) -or $script:imguiAllowFiles.ContainsKey($fromRel)
        if (-not $allowed) {
            Add-LayerViolation 'R5' $fromRel $leaf
        }
    }
}

function Get-StrippedLine([string]$line) {
    if (-not $script:inBlock -and $line.IndexOf('/') -lt 0) { return $line }
    $sb = New-Object System.Text.StringBuilder
    $i = 0
    $inString = $false
    while ($i -lt $line.Length) {
        $c = $line[$i]
        if ($script:inBlock) {
            if ($c -eq '*' -and ($i + 1) -lt $line.Length -and $line[$i + 1] -eq '/') {
                $script:inBlock = $false
                [void]$sb.Append('  ')
                $i += 2
                continue
            }
            if ($c -ne "`r") { [void]$sb.Append(' ') }
            $i++
            continue
        }
        if ($inString) {
            [void]$sb.Append($c)
            if ($c -eq '\' -and ($i + 1) -lt $line.Length) {
                [void]$sb.Append($line[$i + 1])
                $i += 2
                continue
            }
            if ($c -eq '"') { $inString = $false }
            $i++
            continue
        }
        if ($c -eq '"') { $inString = $true; [void]$sb.Append($c); $i++; continue }
        if ($c -eq '/' -and ($i + 1) -lt $line.Length -and $line[$i + 1] -eq '/') { break }
        if ($c -eq '/' -and ($i + 1) -lt $line.Length -and $line[$i + 1] -eq '*') {
            $script:inBlock = $true
            [void]$sb.Append('  ')
            $i += 2
            continue
        }
        [void]$sb.Append($c)
        $i++
    }
    return $sb.ToString()
}

function Read-SourceLines([string]$full) {
    $text = [System.IO.File]::ReadAllText($full)
    # A negative -split limit returns the original string. Regex.Split keeps every line.
    return , ([regex]::Split($text, '\r?\n'))
}

$folderTags = @{}
$unclassified = New-Object System.Collections.Generic.List[string]
$scannedFiles = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
$scanned = 0

function Add-FolderTag([string]$rel, [string]$tag) {
    $folder = $rel.Split('/')[0]
    if (-not $script:folderTags.ContainsKey($folder)) {
        $script:folderTags[$folder] = @{}
    }
    $label = if ($tag) { $tag } else { 'unclassified' }
    $map = $script:folderTags[$folder]
    if (-not $map.ContainsKey($label)) { $map[$label] = 0 }
    $map[$label] = [int]$map[$label] + 1
}

function Invoke-SourceFile([string]$full, [bool]$classify) {
    $rel = Get-RepoRelative $full
    if (-not $rel) { return }
    if (-not $script:scannedFiles.Add($rel)) { return }
    if ($classify) {
        $script:scanned++
        $tag = Get-LayerTag $rel
        Add-FolderTag $rel $tag
        if (-not $tag) {
            $script:unclassified.Add($rel)
            Add-LayerViolation 'R6' $rel 'unclassified'
        }
    }
    $script:inBlock = $false
    foreach ($rawLine in (Read-SourceLines $full)) {
        $line = $rawLine
        if ($line.IndexOf("`r") -ge 0) { $line = $line.Replace("`r", '') }
        $line = Get-StrippedLine $line
        if ($line.IndexOf('#') -lt 0) { continue }
        if ($line -match '^\s*#\s*include\s+"([^"]+)"') {
            $spec = $Matches[1]
            # UnitTests is not classified. Only its imgui includes are rules.
            if (-not $classify -and -not (Test-ImGuiLeaf (Get-HeaderLeaf $spec))) { continue }
            Test-LayerEdge $rel $spec $false
        }
        elseif ($line -match '^\s*#\s*include\s+<([^>]+)>') {
            $spec = $Matches[1].Trim()
            if (-not $classify -and -not (Test-ImGuiLeaf (Get-HeaderLeaf $spec))) { continue }
            Test-LayerEdge $rel $spec $true
        }
    }
}

function Get-SourceFiles([string]$rootFull) {
    $list = New-Object System.Collections.Generic.List[System.IO.FileInfo]
    if (-not (Test-Path -LiteralPath $rootFull)) { return $list }
    foreach ($ext in $script:extensions) {
        Get-ChildItem -Path $rootFull -Recurse -File -Filter $ext -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -notmatch '\\build\\|\\_deps\\' } |
            ForEach-Object { $list.Add($_) }
    }
    return $list
}

foreach ($root in $roots) {
    $full = if ([System.IO.Path]::IsPathRooted($root)) { $root } else { Join-Path $RepoRoot $root }
    foreach ($file in (Get-SourceFiles $full)) {
        Invoke-SourceFile $file.FullName $true
    }
}

# UnitTests stays in the skip list. R5 still forbids imgui there.
if (-not ($Path -and $Path.Count -gt 0)) {
    $tests = Join-Path $RepoRoot 'UnitTests'
    foreach ($file in (Get-SourceFiles $tests)) {
        Invoke-SourceFile $file.FullName $false
    }
}

function Remove-HashComments([string]$text) {
    $sb = New-Object System.Text.StringBuilder
    $inString = $false
    for ($i = 0; $i -lt $text.Length; $i++) {
        $c = $text[$i]
        if ($inString) {
            [void]$sb.Append($c)
            if ($c -eq '\' -and ($i + 1) -lt $text.Length) {
                [void]$sb.Append($text[$i + 1])
                $i++
                continue
            }
            if ($c -eq '"') { $inString = $false }
            continue
        }
        if ($c -eq '"') { $inString = $true; [void]$sb.Append($c); continue }
        if ($c -eq '#') {
            while ($i -lt $text.Length -and $text[$i] -ne "`n") { $i++ }
            if ($i -lt $text.Length) { [void]$sb.Append("`n") }
            continue
        }
        [void]$sb.Append($c)
    }
    return $sb.ToString()
}

function Get-ParenBodies([string]$text, [string]$command) {
    $found = New-Object System.Collections.Generic.List[object]
    $idx = 0
    while (($i = $text.IndexOf($command, $idx, [StringComparison]::Ordinal)) -ge 0) {
        if ($i -gt 0) {
            $prev = $text[$i - 1]
            if ([char]::IsLetterOrDigit($prev) -or $prev -eq '_') {
                $idx = $i + $command.Length
                continue
            }
        }
        $j = $i + $command.Length
        while ($j -lt $text.Length -and [char]::IsWhiteSpace($text[$j])) { $j++ }
        if ($j -ge $text.Length -or $text[$j] -ne '(') {
            $idx = $i + $command.Length
            continue
        }
        $j++
        $depth = 1
        $start = $j
        while ($j -lt $text.Length -and $depth -gt 0) {
            $ch = $text[$j]
            if ($ch -eq '(') { $depth++ }
            elseif ($ch -eq ')') { $depth-- }
            $j++
        }
        $body = $text.Substring($start, ($j - 1) - $start)
        $nameMatch = [regex]::Match($body, '^\s*([A-Za-z_][A-Za-z0-9_]*)')
        $name = if ($nameMatch.Success) { $nameMatch.Groups[1].Value } else { '' }
        $found.Add([pscustomobject]@{ Name = $name; Body = $body })
        $idx = $j
    }
    return $found
}

function Add-VarBody([hashtable]$map, [string]$name, [string]$body) {
    if (-not $name) { return }
    if (-not $map.ContainsKey($name)) {
        $map[$name] = New-Object System.Collections.Generic.List[string]
    }
    $map[$name].Add($body)
}

# Follow ${var} through set / list(APPEND|PREPEND) until nothing new is added.
function Get-ExpandedBodies([string]$body, [hashtable]$vars) {
    $out = New-Object System.Collections.Generic.List[string]
    $queue = New-Object System.Collections.Generic.Queue[string]
    $seenVars = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
    $queue.Enqueue($body)
    while ($queue.Count -gt 0) {
        $cur = $queue.Dequeue()
        $out.Add($cur)
        foreach ($match in [regex]::Matches($cur, '\$\{([A-Za-z_][A-Za-z0-9_]*)\}')) {
            $name = $match.Groups[1].Value
            if (-not $seenVars.Add($name)) { continue }
            if (-not $vars.ContainsKey($name)) { continue }
            foreach ($vb in $vars[$name]) { $queue.Enqueue($vb) }
        }
    }
    return $out
}

function Add-ImGuiSourceTokens([System.Collections.Generic.HashSet[string]]$hits, [string]$body) {
    if ($body -match '(^|[^A-Za-z0-9_])IMGUI_SOURCES([^A-Za-z0-9_]|$)') {
        [void]$hits.Add('IMGUI_SOURCES')
    }
    foreach ($match in [regex]::Matches($body, 'imgui[A-Za-z0-9_]*\.cpp')) {
        [void]$hits.Add($match.Value)
    }
}

function Add-EditorUiTokens([System.Collections.Generic.HashSet[string]]$hits, [string]$body) {
    if ($body -match '(^|[^A-Za-z0-9_])DE_UI_SOURCES([^A-Za-z0-9_]|$)') {
        [void]$hits.Add('DE_UI_SOURCES')
    }
    foreach ($match in [regex]::Matches($body, 'imgui[A-Za-z0-9_]*\.cpp')) {
        [void]$hits.Add($match.Value)
    }
    foreach ($match in [regex]::Matches($body, 'Ui[/\\][A-Za-z0-9_.\/\\-]+\.cpp')) {
        [void]$hits.Add(($match.Value -replace '\\', '/'))
    }
}

$cmakeFiles = New-Object System.Collections.Generic.List[string]
$cmakeSeen = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
function Add-CMakeFile([string]$full) {
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) { return }
    $key = [System.IO.Path]::GetFullPath($full)
    if (-not $script:cmakeSeen.Add($key)) { return }
    $script:cmakeFiles.Add($key)
}

Add-CMakeFile (Join-Path $RepoRoot 'CMakeLists.txt')
# UnitTests stays out of the source scan. Its link line is still R5.
Add-CMakeFile (Join-Path $RepoRoot 'UnitTests\CMakeLists.txt')
$cmakeDir = Join-Path $RepoRoot 'cmake'
if (Test-Path -LiteralPath $cmakeDir) {
    Get-ChildItem -Path $cmakeDir -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Extension -eq '.cmake' -or $_.Name -eq 'CMakeLists.txt' } |
        ForEach-Object { Add-CMakeFile $_.FullName }
}
foreach ($root in $roots) {
    $full = if ([System.IO.Path]::IsPathRooted($root)) { $root } else { Join-Path $RepoRoot $root }
    if (-not (Test-Path -LiteralPath $full -PathType Container)) { continue }
    Get-ChildItem -Path $full -Recurse -File -Filter 'CMakeLists.txt' -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch '\\build\\|\\_deps\\|\\third_party\\' } |
        ForEach-Object { Add-CMakeFile $_.FullName }
}

$varBodies = @{}
$cmakeCalls = New-Object System.Collections.Generic.List[object]
foreach ($cmake in $cmakeFiles) {
    $stripped = Remove-HashComments ([System.IO.File]::ReadAllText($cmake))
    foreach ($call in (Get-ParenBodies $stripped 'set')) {
        Add-VarBody $varBodies $call.Name $call.Body
    }
    foreach ($call in (Get-ParenBodies $stripped 'list')) {
        $listMatch = [regex]::Match($call.Body, '^\s*(APPEND|PREPEND)\s+([A-Za-z_][A-Za-z0-9_]*)')
        if (-not $listMatch.Success) { continue }
        Add-VarBody $varBodies $listMatch.Groups[2].Value $call.Body
    }
    foreach ($command in @('add_library', 'add_executable', 'target_sources', 'target_link_libraries')) {
        foreach ($call in (Get-ParenBodies $stripped $command)) {
            if (-not $call.Name) { continue }
            $cmakeCalls.Add([pscustomobject]@{
                    Command = $command
                    Name    = $call.Name
                    Body    = $call.Body
                })
        }
    }
}

$r5LinkTargets = @{ 'DarkEngine' = $true; 'UnitTests' = $true }
$r7LinkBan = @{ 'DarkEngine' = $true; 'DarkEditorCore' = $true; 'UnitTests' = $true }
$r7SourceExempt = @{ 'DarkUi' = $true; 'imgui_editor' = $true }
# These stay in DarkEngine so UnitTests can call them without ImGui or RmlUi.
$engineUiCpp = @{
    'Ui/MainMenu.cpp' = $true
    'Ui/RmlPaths.cpp' = $true
    'Ui/RmlUploadPool.cpp' = $true
}
$sourceCommands = @{ 'add_library' = $true; 'add_executable' = $true; 'target_sources' = $true }
foreach ($call in $cmakeCalls) {
    $expanded = Get-ExpandedBodies $call.Body $varBodies
    if ($sourceCommands.ContainsKey($call.Command) -and $call.Name -ne 'imgui_editor') {
        $sourceHits = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
        foreach ($body in $expanded) { Add-ImGuiSourceTokens $sourceHits $body }
        foreach ($token in $sourceHits) {
            Add-LayerViolation 'R5' $call.Name $token
        }
    }
    if ($call.Command -eq 'target_link_libraries' -and $r5LinkTargets.ContainsKey($call.Name)) {
        $links = $false
        foreach ($body in $expanded) {
            if ($body -match '(^|[^A-Za-z0-9_])imgui_editor([^A-Za-z0-9_]|$)') { $links = $true; break }
        }
        if ($links) { Add-LayerViolation 'R5' $call.Name 'imgui_editor' }
    }
    # DarkUi is the only target that compiles the shared Ui host sources.
    if ($sourceCommands.ContainsKey($call.Command) -and -not $r7SourceExempt.ContainsKey($call.Name)) {
        $uiHits = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
        foreach ($body in $expanded) { Add-EditorUiTokens $uiHits $body }
        foreach ($token in $uiHits) {
            if ($engineUiCpp.ContainsKey($token)) { continue }
            Add-LayerViolation 'R7' $call.Name $token
        }
    }
    if ($call.Command -eq 'target_link_libraries' -and $r7LinkBan.ContainsKey($call.Name)) {
        $linksUi = $false
        foreach ($body in $expanded) {
            if ($body -match '(^|[^A-Za-z0-9_])DarkUi([^A-Za-z0-9_]|$)') { $linksUi = $true; break }
        }
        if ($linksUi) { Add-LayerViolation 'R7' $call.Name 'DarkUi' }
    }
}

function Read-LayerBaseline([string]$path) {
    $set = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
    if (-not (Test-Path -LiteralPath $path)) { return $set }
    foreach ($raw in [System.IO.File]::ReadAllLines($path)) {
        $t = $raw.Trim()
        if (-not $t -or $t.StartsWith('#')) { continue }
        [void]$set.Add($t)
    }
    return $set
}

$baseline = Read-LayerBaseline $baselinePath
$currentKeys = New-Object System.Collections.Generic.List[string]
foreach ($key in $violationKeys) { $currentKeys.Add($key) }
$currentKeys.Sort([StringComparer]::Ordinal)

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
    $baseline = Read-LayerBaseline $baselinePath
}

$newHits = New-Object System.Collections.Generic.List[string]
foreach ($key in $violationKeys) {
    if (-not $baseline.Contains($key)) { $newHits.Add((Format-LayerKey $key)) }
}
$newHits.Sort([StringComparer]::Ordinal)

$stale = 0
foreach ($old in $baseline) {
    if (-not $violationKeys.Contains($old)) {
        Write-Host "WARN baseline entry no longer occurs: $old"
        $stale++
    }
}

if ($Report) {
    Write-Host "Folder tag counts:"
    $folderNames = @($folderTags.Keys | Sort-Object)
    foreach ($folder in $folderNames) {
        $map = $folderTags[$folder]
        $parts = New-Object System.Collections.Generic.List[string]
        foreach ($label in ($map.Keys | Sort-Object)) {
            $parts.Add(('{0}={1}' -f $label, $map[$label]))
        }
        Write-Host ('  {0}  {1}' -f $folder, ($parts -join ' '))
    }
    $unclassified.Sort([StringComparer]::Ordinal)
    Write-Host ('Unclassified ({0}):' -f $unclassified.Count)
    foreach ($rel in $unclassified) { Write-Host ('  {0}' -f $rel) }
    Write-Host ('Scanned sources: {0}' -f $scanned)
}

$unresolved = $unresolvedQuoted + $unresolvedAngle
Write-Host ('Baseline: {0}' -f $baseline.Count)
Write-Host ('Unresolved includes: {0} (quoted {1}, angle {2})' -f $unresolved, $unresolvedQuoted, $unresolvedAngle)

if ($UpdateBaseline) {
    Write-Host ('Updated {0} ({1})' -f $baselinePath, $baseline.Count)
}

if ($newHits.Count -gt 0) {
    foreach ($line in $newHits) { Write-Host $line }
    Write-Host ('FAIL: {0} new layering violation(s).' -f $newHits.Count)
    if ($stale -gt 0) {
        Write-Host ('WARN: {0} baseline entry(s) no longer occur.' -f $stale)
    }
    exit 1
}

if ($stale -gt 0) {
    Write-Host ('WARN: {0} baseline entry(s) no longer occur.' -f $stale)
}
Write-Host 'OK: layering check passed.'
exit 0
