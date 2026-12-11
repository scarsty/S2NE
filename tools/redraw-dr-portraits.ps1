param([int]$Concurrency = 3)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$output = Join-Path $root 'S2NE\out\dr-portrait-redraw'
$report = Get-Content (Join-Path $root 'S2NE\out\dr-controls-portraits-backup\report.json') -Raw | ConvertFrom-Json
$excluded = @($report.portraits.file)
$images = @(Get-ChildItem (Join-Path $root 'dr\texture\portraits') -Filter *.png -File | Where-Object Name -NotIn $excluded)
if (!$env:OPENAI_API_KEY -or !$env:OPENAI_BASE_URL -or !$env:S2NE_IMAGEGEN_CLI -or !$env:S2NE_IMAGEGEN_PYTHON) {
    throw 'Set OPENAI_API_KEY, OPENAI_BASE_URL, S2NE_IMAGEGEN_CLI and S2NE_IMAGEGEN_PYTHON externally before running.'
}
$cli = (Resolve-Path -LiteralPath $env:S2NE_IMAGEGEN_CLI).Path
$python = (Resolve-Path -LiteralPath $env:S2NE_IMAGEGEN_PYTHON).Path
$prompt = 'Faithfully enhance and repaint image 1, not redesign it. Images 2 and 3 are STYLE references only, never identity references. Highest priority: retain original expression, eye and mouth shapes, gaze, facial proportions, apparent age, species, hairstyle or helmet silhouette, pose, viewing direction and crop. Keep original costume structure, accessories and recognizable color identities. Add fine painted details, material textures, controlled highlights and coherent shadows; correct muddy colors and palette noise without changing the character. Do not beautify into another person, change expression, add ornaments or invent costume details. If image 1 depicts a monster, creature, object, or emblem, keep that subject; never replace it with a human. Match the polished fantasy tactical RPG portrait illustration style of images 2 and 3, not photographic realism: crisp elegant linework, smooth painted shading, refined hair or metal. Do not copy reference characters. Keep the whole original silhouette and head inside the canvas, matching original composition. One portrait only. No text, labels, borders, watermark, extra faces or panels. Uniform flat magenta #ff00ff outside the silhouette for cutout, no magenta within the subject. Portrait aspect ratio 106:124.'
$results = $images | ForEach-Object -Parallel {
    $image = $_
    $target = Join-Path $using:output ('raw\' + $image.Name)
    if (Test-Path -LiteralPath $target) { return }
    $log = Join-Path $using:output ($image.BaseName + '.log')
    & $using:python $using:cli edit --model gpt-image-2 --image $image.FullName --image (Join-Path $using:root 'texture\portraits\20.png') --image (Join-Path $using:root 'texture\portraits\16.png') --prompt $using:prompt --size 1024x1200 --quality medium --output-format png --out $target *> $log
    [pscustomobject]@{ Name=$image.Name; ExitCode=$LASTEXITCODE; Exists=(Test-Path -LiteralPath $target) }
} -ThrottleLimit $Concurrency
$results | ConvertTo-Json | Set-Content (Join-Path $output 'generation-results.json') -Encoding utf8
$failures = @($results | Where-Object { $_.ExitCode -ne 0 -or -not $_.Exists })
if ($failures.Count) { throw "Portrait generation failures: $($failures.Name -join ', ')" }
"Generated or reused $($images.Count) remaining portraits."
