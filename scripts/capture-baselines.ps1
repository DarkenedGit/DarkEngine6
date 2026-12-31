#Requires -Version 5.1
<#
.SYNOPSIS
    Frame captures live in the Crisper repo.

.DESCRIPTION
    DarkEngine6 no longer ships Sandbox.exe or SandboxEditor.exe.
    Record baselines from the Crisper checkout:

        D:\DarkDev\Crisper\scripts\capture-baselines.ps1 -Config Release

    The engine still parses -capture-frame in Core/FrameCapture.
#>
[CmdletBinding()]
param(
    [string]$Config = "Release"
)

Write-Host "Frame captures run from the Crisper repo: scripts/capture-baselines.ps1 -Config $Config"
Write-Host "This engine tree has no Sandbox.exe or SandboxEditor.exe."
exit 1
