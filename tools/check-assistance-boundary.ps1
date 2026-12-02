param([Parameter(Mandatory=$true)][string]$InteractionLog)
$ErrorActionPreference = 'Stop'
$tokens = $null
$errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'check-semantic-campaign.ps1'), [ref]$tokens, [ref]$errors)
if ($errors.Count) { throw $errors }
$definition = $ast.Find({param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Test-AssistanceBoundary'}, $true)
. ([scriptblock]::Create($definition.Extent.Text))
$records = @(Get-Content -LiteralPath $InteractionLog -Tail 2 | ForEach-Object { $_ | ConvertFrom-Json })
if ($records[0].request.id -ne 888 -or $records[0].request.cmd -ne 'battle_cancel' -or $records[1].request.id -ne 889 -or $records[1].request.cmd -ne 'assist_experience') { throw 'Expected original requests 888/889' }
foreach ($record in $records) {
    if (Test-AssistanceBoundary $record.response.state) { throw 'Computer phase incorrectly permits assistance' }
}
$idle = $records[0].response.state | ConvertTo-Json -Depth 100 | ConvertFrom-Json
$idle.computer_actions = $false
$idle.scene = 'battle'
if (!(Test-AssistanceBoundary $idle)) { throw 'Idle player boundary rejected' }
foreach ($field in @('computer_actions','movement_active','combat_feedback_active','campaign_rewards','reward_report','campaign_defeated')) {
    $idle.$field = $true
    if (Test-AssistanceBoundary $idle -AllowGrowth) { throw "Unsafe boundary accepted: $field" }
    $idle.$field = $false
}
foreach ($modal in @('growth','learning','experience')) {
    $idle.modal = $modal
    if (Test-AssistanceBoundary $idle) { throw 'Growth boundary permits another assistance request' }
    if (!(Test-AssistanceBoundary $idle -AllowGrowth)) { throw 'Original growth confirmation rejected' }
}
foreach ($modal in @('campaign','spirit_sight','skills')) {
    $idle.modal = $modal
    if (Test-AssistanceBoundary $idle -AllowGrowth) { throw "Modal incorrectly accepted: $modal" }
}
Write-Host 'PASS: original requests 888/889 and assistance response boundaries'
