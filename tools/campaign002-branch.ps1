function Get-CampaignBoundary($State) {
    if ($State.choosing) { return 'branch' }
    if ($State.reward_report -or $State.campaign_rewards) { return 'reward' }
    if ($State.interbattle) { return 'hub' }
    if ($State.modal -in @('growth','learning','experience')) { return 'growth' }
    if ($State.campaign_dialogue -and $State.response_required) { return 'dialogue' }
    if ($State.scene -eq 'battle' -and !$State.computer_actions -and !$State.input_locked -and !$State.combat_feedback_active -and !$State.movement_active -and $State.modal -eq 'none') { return 'battle-input' }
    return 'advancing'
}

function Get-CampaignProgressKey($State) {
    $units=@($State.units|ForEach-Object {@($_.id,$_.hp,$_.mp,$_.st,$_.x,$_.y,$_.status_flags,$_.action_state,$_.action_points)})
    @($State.stage,$State.turn,$State.scene,$State.prologue_phase,$State.story_event,$State.story_line,$State.choosing,$State.briefing,$State.deployment_requested,$State.campaign_rewards,$State.reward_report,$State.battle_state,$State.modal,$State.interaction.context,$State.interaction.mode,$State.computer_actions,$State.ai_skill_pending,$State.movement_active,$State.combat_feedback_active,$State.text_revealing,$State.dialogue.page,$State.dialogue.text,$State.ending.page,$State.ending.done,$State.ending.description,$units)|ConvertTo-Json -Depth 8 -Compress
}

function Update-CampaignProgressWatch($Watch, $State, [DateTime]$Now) {
    $key=Get-CampaignProgressKey $State
    if($null -eq $Watch.key -or $Watch.key -cne $key){$Watch.key=$key;$Watch.since=$Now}
    return ($Now-$Watch.since).TotalSeconds -ge 60
}

function Get-CampaignPromotionPool($Candidates, $Tried, $Source) {
    $untried=@($Candidates|Where-Object{$_.kind -notin @($Tried) -and $_.kind -ne $Source})
    if($untried.Count){return $untried}
    return $Candidates
}

function Invoke-CampaignRosterAudit($State, $Attempts, [scriptblock]$Dispatch, $Audit) {
    foreach($index in @($State.units|ForEach-Object{$_.index})){
        $u=$State.units[$index]
        $entry=@{id=$u.id;name=$u.name;source=$u.class_id;level=$u.level;xp=$u.xp;status='not_eligible'}
        if(!$u.promotion_eligible){$Audit.Add($entry);continue}
        if(!$State.interbattle -and !$u.selectable){$entry.status='eligible_but_not_selectable';$Audit.Add($entry);continue}
        if(!$State.interbattle){$State=& $Dispatch @{cmd='select_unit';index=$index}}
        $State=& $Dispatch @{cmd='promotion_open';index=$index}
        $before=$State.units[$index]
        $entry.candidates=@($State.promotion_candidates)
        $pool=@(Get-CampaignPromotionPool $entry.candidates $Attempts[[string]$u.id] $before.class_id)
        if(!$pool.Count){throw 'Original promotion menu has no legal candidates'}
        $choice=Get-Random -InputObject $pool
        $entry.chosen=$choice.kind
        $State=& $Dispatch @{cmd='promotion_choose';index=$choice.index}
        $groups=@(0..10|Where-Object{$choice.training_mask -band (1 -shl $_)})
        if($groups.Count){$entry.training=Get-Random -InputObject $groups;$State=& $Dispatch @{cmd='promotion_train';group=$entry.training}}
        $State=& $Dispatch @{cmd='promotion_confirm'}
        if(($State.units[$index].abilities -band $before.abilities) -ne $before.abilities){throw 'Original promotion lost existing ability bits'}
        $entry.equipment_before=$before.equipment
        $entry.equipment_after=$State.units[$index].equipment
        $entry.status='committed'
        $Attempts[[string]$u.id]=@(@($Attempts[[string]$u.id])+$before.class_id+$choice.kind|Sort-Object -Unique)
        $Audit.Add($entry)
        if(!$State.interbattle){$State=& $Dispatch @{cmd='battle_cancel'}}
    }
    return $State
}

function New-CampaignBranchRequest($State, [int]$Index, [string]$ExpectedText) {
    if ((Get-CampaignBoundary $State) -ne 'branch') { throw 'No original branch pending; duplicate selection refused' }
    $choice = @($State.choices | Where-Object { $_.index -eq $Index })
    if ($choice.Count -ne 1 -or !$ExpectedText -or $choice[0].text -cne $ExpectedText) { throw 'Branch index/text mismatch; review original CLI choices' }
    return @{cmd='story_choose';index=$Index;expect_before=@{choosing=$true;stage=$State.stage;story_event=$State.story_event;story_line=$State.story_line}}
}

function Assert-CampaignBranchReceipt($Before, $After) {
    if ($After.choosing -and $Before.stage -eq $After.stage -and $Before.story_event -eq $After.story_event) { throw 'Branch receipt still at original choice; do not retry' }
    if ($After.stage -ne $Before.stage) { throw 'Unexpected stage transition in branch receipt; review before continuation' }
}

function Assert-CampaignResumeRoute($State, $Batch, [bool]$BranchFile) {
    $branch = (Get-CampaignBoundary $State) -eq 'branch'
    if ($BranchFile -ne $branch) { throw 'Resume route mismatch: branch uses branch-resume.json; ordinary uses resume.json' }
    if ($branch -and (@($Batch).Count -ne 1 -or $Batch[0].cmd -ne 'story_choose')) { throw 'Branch resume must contain exactly one reviewed story_choose' }
    if (!$branch -and @($Batch | Where-Object { $_.cmd -eq 'story_choose' }).Count) { throw 'Story selection rejected outside branch route' }
}
