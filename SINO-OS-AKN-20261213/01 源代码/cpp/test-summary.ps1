[CmdletBinding(DefaultParameterSetName='Directory')]
param(
    [Parameter(Mandatory=$true, ParameterSetName='Directory')][string]$RunDirectory,
    [Parameter(Mandatory=$true, ParameterSetName='File')][string]$ReportFile
)
$ErrorActionPreference = 'Stop'
$summary = Join-Path $PSScriptRoot 'Source Code/tests/host/test-summary.js'
if ($PSCmdlet.ParameterSetName -eq 'File') {
    & node $summary --report $ReportFile
} else {
    & node $summary $RunDirectory
}
exit $LASTEXITCODE
