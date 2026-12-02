param([string]$Fixture)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\campaign002-branch.ps1"
function Reject([scriptblock]$Action) {
    $rejected=$false
    try { & $Action } catch { $rejected=$true }
    if (!$rejected) { throw 'Expected branch gate rejection' }
}
$watch=@{key=$null;since=[DateTime]::UtcNow}
$now=[DateTime]::UtcNow
$probe=[pscustomobject]@{stage=127;turn=8;scene='battle';units=@();interaction=@{context='none';mode='input'}}
if(Update-CampaignProgressWatch $watch $probe $now){throw 'Initial state stalled'}
if(Update-CampaignProgressWatch $watch $probe $now.AddSeconds(59)){throw 'Stalled before 60s'}
if(!(Update-CampaignProgressWatch $watch $probe $now.AddSeconds(60))){throw 'Heartbeat/observe reset the stall clock'}
$probe.turn=9
if(Update-CampaignProgressWatch $watch $probe $now.AddSeconds(61)){throw 'Real turn progress did not reset clock'}
if(Update-CampaignProgressWatch $watch $probe $now.AddSeconds(120)){throw 'Reset clock expired early'}
if(!(Update-CampaignProgressWatch $watch $probe $now.AddSeconds(121))){throw 'Reset clock did not expire'}
Write-Host 'PASS: semantic 60s stall, real-progress reset, heartbeat/observe cannot reset'
$probe|Add-Member ending ([pscustomobject]@{page=1;done=$false;description='movie4 frame=1'})
$null=Update-CampaignProgressWatch $watch $probe $now.AddSeconds(122)
$probe.ending.description='movie4 frame=2'
if(Update-CampaignProgressWatch $watch $probe $now.AddSeconds(181)){throw 'Actual movie frame did not reset clock'}
if(!(Update-CampaignProgressWatch $watch $probe $now.AddSeconds(241))){throw 'Repeated ending frame incorrectly reset clock'}
Write-Host 'PASS: real ending frame progress resets, repeated frame does not'
$pool=@(Get-CampaignPromotionPool @(@{kind=1},@{kind=2}) @(1) 3)
if($pool.Count-ne1-or$pool[0].kind-ne2){throw 'Untried promotion preference failed'}
if(@(Get-CampaignPromotionPool @(@{kind=1}) @(1) 3).Count-ne1){throw 'All-tried fallback lost legal candidate'}
if(@(Get-CampaignPromotionPool @() @() 3).Count){throw 'Empty candidate set invented a promotion'}
Write-Host 'PASS: untried preference, all-tried fallback, empty-candidate rejection'
$script:promotionCalls=[Collections.Generic.List[string]]::new()
$fixtureState=[pscustomobject]@{interbattle=$false;units=@(
    [pscustomobject]@{index=0;id=1;name='eligible';class_id=2;level=11;xp=0;promotion_eligible=$true;selectable=$true;abilities=4;equipment=@(1)},
    [pscustomobject]@{index=1;id=2;name='ineligible';class_id=2;level=9;xp=0;promotion_eligible=$false;selectable=$true;abilities=0},
    [pscustomobject]@{index=2;id=3;name='undeployed';class_id=2;level=11;xp=0;promotion_eligible=$true;selectable=$false;abilities=0}
);promotion_candidates=@(@{index=0;kind=7;training_mask=1})}
$audit=[Collections.Generic.List[object]]::new()
$null=Invoke-CampaignRosterAudit $fixtureState @{} {param($q) $script:promotionCalls.Add($q.cmd);if($q.cmd-eq'select_unit'-and$q.index-ne0){throw 'Selection bypassed original eligibility/deployment'};return $fixtureState} $audit
if(@($script:promotionCalls|Where-Object{$_-eq'promotion_confirm'}).Count-ne1-or$audit[1].status-ne'not_eligible'-or$audit[2].status-ne'eligible_but_not_selectable'){throw 'Automatic roster audit did not enforce positive/negative cases'}
$controller=Get-Content "$PSScriptRoot\invoke-campaign002-actions.ps1" -Raw
if($controller-notmatch 'if\(\$PromoteRoster -or \$SettleAutomaticRound\)' -or $controller-notmatch '\$s=Audit-Roster \$s'){throw 'Original automatic controller is not wired to roster audit'}
Write-Host 'PASS: automatic path audit wiring, legal commit, ineligible skip, undeployed gate'
if(!$Fixture){return}
$s=Get-Content $Fixture -Raw|ConvertFrom-Json
if ((Get-CampaignBoundary $s) -ne 'branch' -or $s.choices.Count -ne 2) { throw 'Expected real 117 two-choice fixture' }
foreach($choice in $s.choices) {
    $q=New-CampaignBranchRequest $s $choice.index $choice.text
    if ($q.index -ne $choice.index -or $q.expect_before.story_event -ne $s.story_event -or $q.expect_before.ContainsKey('choices')) { throw 'Original event identity lost or display-only fields leaked into precondition' }
    Assert-CampaignResumeRoute $s @(@{cmd='story_choose'}) $true
}
Reject { New-CampaignBranchRequest $s -1 '' }
Reject { New-CampaignBranchRequest $s 0 'incorrect text' }
Reject { Assert-CampaignResumeRoute $s @(@{cmd='story_choose'}) $false }
Reject { Assert-CampaignResumeRoute $s @(@{cmd='wait'}) $true }
Reject { Assert-CampaignBranchReceipt $s $s }
$after=$s|ConvertTo-Json -Depth 100|ConvertFrom-Json
$after.choosing=$false
Assert-CampaignBranchReceipt $s $after
Reject { New-CampaignBranchRequest $after 0 $s.choices[0].text }
Reject { Assert-CampaignResumeRoute $after @(@{cmd='story_choose'}) $false }
Assert-CampaignResumeRoute $after @(@{cmd='observe'}) $false
Write-Host 'PASS: real 117 north/south text, unselected state, duplicate receipt and split resume gates'
