param(
    [string]$ContentRoot = (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent),
    [string]$Output = (Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'class-catalog'),
    [string]$AuthorizedImages
)

$ErrorActionPreference = 'Stop'
$encoding = [Text.Encoding]::GetEncoding(950, [Text.EncoderFallback]::ExceptionFallback, [Text.DecoderFallback]::ExceptionFallback)

function Read-Classes($Folder, $Edition) {
    $data = [IO.File]::ReadAllBytes((Join-Path $Folder 'KINDSP.BIN'))
    $count = [BitConverter]::ToUInt16($data, 4)
    $records = [BitConverter]::ToUInt32($data, 18)
    $branches = [BitConverter]::ToUInt32($data, 0)
    if (!$count -or $records + 37 * $count -gt $data.Length -or $branches + 8 * $count -gt $data.Length) {
        throw "Invalid class table: $Folder"
    }
    for ($id = 1; $id -le $count; $id++) {
        $record = $records + 37 * ($id - 1)
        $length = 0
        while ($length -lt 14 -and $data[$record + $length]) { $length++ }
        $name = $encoding.GetString($data, $record, $length).Trim()
        if (!$name) { throw "Missing class name: $Edition-$id" }
        $targets = @(for ($j = 0; $j -lt 8; $j++) {
            $target = [int]$data[$branches + 8 * ($id - 1) + $j]
            if (!$target) { break }
            if ($target -gt $count) { throw "Invalid promotion target: $Edition-$id -> $target" }
            $target
        })
        [pscustomobject]@{ Id = $id; Name = $name; Targets = $targets }
    }
}

function Read-OriginalDrClasses($Folder) {
    $source = Join-Path $Folder 'S2NE\analysis\content-imports\dr\legacy-preview\classes.json'
    if (!(Test-Path -LiteralPath $source -PathType Leaf)) { $source = Join-Path $Folder 'json\dr\classes.json' }
    $table = Get-Content -LiteralPath $source -Raw -Encoding UTF8 | ConvertFrom-Json
    $sourceIds = @{}
    foreach ($entry in $table.records) {
        $sourceIds.Add([int]$entry.id, [int]$entry.source_id)
    }
    foreach ($entry in $table.records | Sort-Object source_id) {
        $targets = @(foreach ($target in $entry.promotion_targets) {
            if (!$sourceIds.ContainsKey([int]$target)) { throw "Unknown original DR promotion target: $target" }
            $sourceIds[[int]$target]
        })
        [pscustomobject]@{ Id = [int]$entry.source_id; Name = $entry.name; Targets = $targets }
    }
}

function Read-OriginalS1Classes($Folder) {
    $source = Join-Path $Folder 'S2NE\analysis\content-imports\s1\import'
    $table = Get-Content -LiteralPath (Join-Path $source 'source-classes.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    $chains = Get-Content -LiteralPath (Join-Path $source 'source-class-chains.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    $ids = @($table | ForEach-Object { [int]$_.source_id })
    $promotions = @{}
    foreach ($chain in $chains.promotions) {
        $id = [int]$chain[0]
        $targets = @($chain | Select-Object -Skip 1 | ForEach-Object { [int]$_ })
        if ($id -notin $ids -or @($targets | Where-Object { $_ -notin $ids }).Count) {
            throw "Invalid original S1 promotion row: $id"
        }
        $promotions.Add($id, $targets)
    }
    foreach ($entry in $table | Sort-Object source_id) {
        $id = [int]$entry.source_id
        [pscustomobject]@{ Id = $id; Name = $entry.name; Targets = $promotions[$id] }
    }
}

function Get-ImageSource($Edition, $Id) {
    if ($Edition -eq 'dr') {
        return Join-Path $root ('exported-battle-characters\dr\characters\{0:D3}\action-00\direction-1\0.png' -f $Id)
    }
    Join-Path (Join-Path $AuthorizedImages $Edition) "$Id.png"
}

function Escape([string]$Text) { [Net.WebUtility]::HtmlEncode($Text) }

function Get-ClassIllustration($Row, $Edition) {
    $kind = switch -Regex ($Row.Name) {
        '龍|獸|怪|妖|魔物|狼|虎|獅|蛇|蟲|精靈' { 'beast'; break }
        '弓|弩|弦|射' { 'archer'; break }
        '牧|修士|修女|僧|祭|神官|聖職|教士|主教' { 'cleric'; break }
        '魔|法|巫|術|賢' { 'mage'; break }
        '騎|槍|戟' { 'lancer'; break }
        '斧|蠻|狂戰' { 'axe'; break }
        default { 'guard' }
    }
    $armor = if ($Edition -eq 'dr') { '#b85e40' } else { '#3980a5' }
    $body = '<path fill="#283548" d="M10 15h12v3h3v8h-5v5h-3v-5h-2v5h-4v-5H7v-8h3z"/><path fill="{0}" d="M10 17h12v7H10z"/><path fill="#edbb8e" d="M12 8h8v8h-8z"/><path fill="#49435a" d="M11 7h10v4H11z"/><path fill="#253146" d="M18 12h2v2h-2z"/>' -f $armor
    $gear = switch ($kind) {
        'beast' { '<path fill="#79445d" d="M4 24h4v-7h5v-5h4V6h3v4h4V7h3v5h3v9h-7v8h-4v-5h-5v5h-4v-6H7v4H4z"/><path fill="#de8d79" d="M18 16h10v5h-8v3h-5v-5h3z"/><path fill="#ffdc7a" d="M24 13h2v2h-2z"/>' }
        'archer' { '<path fill="none" stroke="#cda36a" stroke-width="2" d="M24 6l6 6v8l-6 6z"/><path stroke="#fff2c5" d="M19 16h12m-3-3 3 3-3 3"/>' }
        'cleric' { '<path fill="#f4e1a1" d="M25 6h2v4h4v2h-4v17h-2V12h-4v-2h4zM14 17h4v7h-4z"/>' }
        'mage' { '<path fill="#6e55a3" d="M7 10h5V6h3V2h3v4h3v4h3v2H7z"/><path fill="#d6a465" d="M26 11h2v18h-2z"/><path fill="#a993eb" d="M25 5h4v2h2v4h-2v2h-4v-2h-2V7h2z"/>' }
        'lancer' { '<path fill="#d6a465" d="M26 10h2v20h-2z"/><path fill="#b9daeb" d="M27 2l4 7-4 5-4-5zM10 7v5h11V7l-3-2h-5z"/>' }
        'axe' { '<path fill="#d6a465" d="M25 8h2v21h-2z"/><path fill="#b9daeb" d="M18 7h12v7h-4l-2 4h-6z"/>' }
        default { '<path fill="#b9daeb" d="M26 4h3v13h-3zM23 17h9v2h-9z"/><path fill="#d6a465" d="M26 19h3v5h-3z"/><path fill="#d9b677" d="M2 16h10v8l-5 4-5-4z"/><path fill="#7c6150" d="M6 18h2v7H6z"/>' }
    }
    if ($kind -eq 'beast') { $body = '' }
    '<svg class="illustration" width="48" height="48" viewBox="0 0 32 32" aria-hidden="true" shape-rendering="crispEdges"><rect width="32" height="32" rx="4" fill="#263249"/><path fill="#3c4a60" d="M3 27h26v3H3z"/>{0}{1}</svg>' -f $body, $gear
}

$root = (Resolve-Path -LiteralPath $ContentRoot).Path
$neRoot = Join-Path $root 'ne'
if (!(Test-Path -LiteralPath (Join-Path $neRoot 'KINDSP.BIN') -PathType Leaf)) { $neRoot = $root }
$classes = [ordered]@{ ne = @(Read-Classes $neRoot 'ne'); dr = @(Read-OriginalDrClasses $root); s1 = @(Read-OriginalS1Classes $root) }
$headings = @{ ne = 'NE · 北方密使'; dr = 'DR · 復仇魔神'; s1 = 'S1 · 一代英雄' }
$navigation = foreach ($edition in $classes.Keys) { '<a href="#{0}">{1}</a>' -f $edition, $headings[$edition] }
$options = foreach ($edition in $classes.Keys) { '<option value="{0}">{1}</option>' -f $edition, $edition.ToUpperInvariant() }
$imageNote = '預設插圖為依職業名稱選用的像素示意圖，同類職業共用圖樣，並非遊戲內的實際造型。'
if ($AuthorizedImages) {
    $AuthorizedImages = (Resolve-Path -LiteralPath $AuthorizedImages).Path
    foreach ($edition in $classes.Keys) {
        foreach ($row in $classes[$edition]) {
            $source = Get-ImageSource $edition $row.Id
            if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing authorized image for $edition-$($row.Id): $source" }
        }
    }
    $imageNote = '插圖為各版本遊戲中的戰鬥精靈。DR 採用原版造型，不含移植版替換及 NPC 副本。S1 顯示替換為 NE／DR 造型之前的原版戰場造型；同職業優先顯示友軍版本。'
}
if (Test-Path -LiteralPath $Output) { throw "Output already exists; choose a new directory: $Output" }
$outputFolder = (New-Item -Path $Output -ItemType Directory).FullName

$sections = foreach ($edition in $classes.Keys) {
    $heading = $headings[$edition]
    $byId = @{}
    foreach ($entry in $classes[$edition]) { $byId[$entry.Id] = $entry }
    $cards = foreach ($row in $classes[$edition]) {
        $key = "$edition-$($row.Id)"
        $name = Escape $row.Name
        if ($AuthorizedImages) {
            $relative = "images/$edition/$($row.Id).png"
            $source = Get-ImageSource $edition $row.Id
            $destination = Join-Path (Join-Path (Join-Path $outputFolder 'images') $edition) "$($row.Id).png"
            New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
            Copy-Item -LiteralPath $source -Destination $destination
            $icon = "<img src=`"$relative`" alt=`"$name`" loading=`"lazy`">"
        } else {
            $icon = Get-ClassIllustration $row $edition
        }
        $links = @(foreach ($target in $row.Targets) {
            if ($edition -eq 'dr' -and $target -eq $row.Id) { continue }
            $targetName = Escape $byId[$target].Name
            "<a href=`"#$edition-$target`">$targetName <small>#$target</small></a>"
        })
        $branches = if ($links.Count) { "<details><summary>轉職 ($($links.Count))</summary><p>$($links -join '、')</p></details>" } else { '' }
        "<li class=`"class-card`" id=`"$key`" data-name=`"$name`" data-id=`"$($row.Id)`">$icon<h3><small>#$($row.Id)</small> $name</h3>$branches</li>"
    }
    @"
<section id="$edition">
<h2>$heading <small>$($classes[$edition].Count) 筆</small></h2>
<ul class="class-grid" role="list">
$($cards -join "`n")
</ul>
</section>
"@
}

$page = @"
<!doctype html>
<html lang="zh-Hant">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>S2NE 職業圖鑑 · NE / DR / S1</title>
<style>
:root{color-scheme:light dark;font-family:system-ui,"Microsoft JhengHei",sans-serif}
body{max-width:72rem;margin:2rem auto;padding:0 1rem;line-height:1.6}
h1,h2{line-height:1.2} h2{border-bottom:2px solid #548388;padding-bottom:.4rem}
small{font-size:.78em} a{color:LinkText} nav{display:flex;gap:1rem;flex-wrap:wrap}
input,select{font:inherit;margin-inline:.35rem .75rem;max-width:100%}
.class-grid{display:grid;grid-template-columns:repeat(5,minmax(0,1fr));gap:.45rem;list-style:none;margin:0;padding:0}
.class-card{min-width:0;padding:.4rem;border:1px solid #80808055;border-radius:.35rem;text-align:center;overflow-wrap:anywhere}
.class-card:target{outline:2px solid #e4a735;outline-offset:-2px}
.class-card h3,.class-card p{margin:.2rem 0}
.class-card h3{font-size:1rem} .class-card p,.class-card details{font-size:.85rem}
.class-card summary{cursor:pointer}
img,.illustration{vertical-align:middle}
@media(max-width:52rem){.class-grid{grid-template-columns:repeat(3,minmax(0,1fr))}}
@media(max-width:36rem){.class-grid{grid-template-columns:repeat(2,minmax(0,1fr))}input,select{margin-bottom:.35rem}}
@media(max-width:21rem){.class-grid{grid-template-columns:1fr}}
</style>
<header>
<h1>S2NE 職業圖鑑</h1>
<p>資料來源：NE 職業表、原版 DR 和 S1 職業表。編號只在各自版本內有效；同名職業也可能有不同去向。此表只列固定分支，不含依角色、能力、道具或設定動態判斷的轉職選項。</p>
<p>$imageNote</p>
<nav aria-label="版本跳轉">$($navigation -join '')</nav>
</header>
<main>
<p id="filters" hidden><label>搜尋 <input id="query" type="search" placeholder="職業名稱或完整編號"></label><label>版本 <select id="edition"><option value="">全部</option>$($options -join '')</select></label><output id="total" aria-live="polite"></output></p>
$($sections -join "`n")
</main>
<script>
const query = document.getElementById('query');
const edition = document.getElementById('edition');
const sections = [...document.querySelectorAll('main section')];
function filter() {
    const term = query.value.trim().replace(/^#/, '').toLowerCase();
    const numeric = /^\d+$/.test(term);
    let total = 0;
    for (const section of sections) {
        section.hidden = Boolean(edition.value && edition.value !== section.id);
        for (const card of section.querySelectorAll('.class-card')) {
            card.hidden = numeric ? Number(card.dataset.id) !== Number(term) : !card.dataset.name.toLowerCase().includes(term);
            if (!section.hidden && !card.hidden) total++;
        }
    }
    document.getElementById('total').textContent = total + ' 筆';
}
function reveal() {
    const target = document.getElementById(location.hash.slice(1));
    if (!target || (!target.hidden && !target.closest('section').hidden)) return;
    query.value = edition.value = '';
    filter();
    target.scrollIntoView();
}
query.addEventListener('input', filter);
edition.addEventListener('change', filter);
addEventListener('hashchange', reveal);
document.addEventListener('click', event => {
    const link = event.target.closest('a');
    if (link && link.hash === location.hash) reveal();
});
document.getElementById('filters').hidden = false;
filter();
</script>
</html>
"@

[IO.File]::WriteAllText((Join-Path $outputFolder 'index.html'), $page, [Text.UTF8Encoding]::new($false))
Write-Output "NE: $($classes.ne.Count); DR: $($classes.dr.Count); S1: $($classes.s1.Count); output: $outputFolder"
