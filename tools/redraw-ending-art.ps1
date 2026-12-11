param([int]$Concurrency = 3)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$output = Join-Path $root 'S2NE\out\art-refinement'
$jobs = @()
$jobs += [pscustomobject]@{ Key='ne-portrait-0'; Source=(Join-Path $root 'texture\portraits\0.png'); Kind='portrait' }
foreach ($domain in @('ne', 'dr')) {
    $folder = Join-Path $root 'texture\ending'
    if ($domain -eq 'dr') { $folder = Join-Path $root 'dr\texture\ending' }
    foreach ($image in Get-ChildItem $folder -Filter *.png -File) {
        $jobs += [pscustomobject]@{ Key="$domain-ending-$($image.BaseName)"; Source=$image.FullName; Kind='ending' }
    }
}
foreach ($id in @(26,38,40,78,158,174,182,184,216,226,232,236,22)) {
    $jobs += [pscustomobject]@{ Key="dr-portrait-$id"; Source=(Join-Path $root "S2NE\out\dr-controls-portraits-backup\portraits\$id.png"); Kind='restore' }
}
New-Item -ItemType Directory -Force (Join-Path $output 'raw') | Out-Null
$jobs | ConvertTo-Json | Set-Content (Join-Path $output 'jobs.json') -Encoding utf8
if (!$env:OPENAI_API_KEY -or !$env:OPENAI_BASE_URL -or !$env:S2NE_IMAGEGEN_CLI -or !$env:S2NE_IMAGEGEN_PYTHON) {
    throw 'Set OPENAI_API_KEY, OPENAI_BASE_URL, S2NE_IMAGEGEN_CLI and S2NE_IMAGEGEN_PYTHON externally before running.'
}
$cli = (Resolve-Path -LiteralPath $env:S2NE_IMAGEGEN_CLI).Path
$python = (Resolve-Path -LiteralPath $env:S2NE_IMAGEGEN_PYTHON).Path
$results = $jobs | ForEach-Object -Parallel {
    $job = $_
    $target = Join-Path $using:output "raw\$($job.Key).png"
    if (Test-Path -LiteralPath $target) { return }
    $images = @('--image', $job.Source)
    if ($job.Kind -eq 'portrait') {
        $images += @('--image', (Join-Path $using:root 'texture\ending\28.png'))
        $prompt = 'Repaint image 1 as a close-up portrait of the SAME character shown full-body in image 2. Image 2 is the authoritative identity reference: youthful androgynous fantasy dancer, long black hair, warm golden eyes, fine delicate facial features, white pale-green clothing and gold jewelry. Keep the head-and-shoulder crop and painted detail quality of image 1, but remove the aggressive scowl, heavy masculine brow and harsh angular face. Relax eyebrows and mouth into a calm approachable expression, subtle confidence, no exaggerated smile. Faithfully match image 2 face, hair and costume identity. Do not turn the full-body reference into a tiny figure. One head-and-shoulders portrait. Flat magenta #ff00ff outside the silhouette, no text or border.'
    } elseif ($job.Kind -eq 'restore') {
        $prompt = 'Faithfully restore and refine this original fantasy tactical RPG portrait or creature icon. Preserve exactly the original subject, species, expression, age, facial proportions, hair or helmet, outfit, recognizable colors, pose, viewing direction and crop. Do NOT redesign into a different character. If full-body creature, monster, emblem or object, retain that entire subject and silhouette, never substitute a human head. Add crisp elegant painted details, material texture, refined highlights, coherent shading and clean rich colors in a polished hand-painted fantasy RPG illustration style, not photographic realism. Keep the subject entirely inside the frame. Only replace the old noisy background outside the subject with uniform flat magenta #ff00ff for cutout. No labels, borders or extra subjects.'
    } else {
        $prompt = 'Faithfully repaint and enhance this existing fantasy RPG ending illustration in a polished hand-painted fantasy illustration style: crisp elegant linework, detailed hair, fabric, metal, controlled highlights, coherent lighting and rich clean colors. Keep exactly the original characters and their identity, age, hairstyle, clothing, colors, species, scene, story, camera, composition and atmosphere. Preserve character count and recognizable gesture. Improve anatomy and make the body action natural and coordinated: plausible shoulders, elbows, wrists, hands and fingers, balanced torso, hips, knees and feet, clean limb connections, natural perspective. Correct awkward joints or foreshortening without inventing a different pose or costume. For landscape-only images, retain the original geography, coastline, ship or structures and viewpoint; refine texture and lighting only. Retain black backgrounds, silhouette scenes, framing and any existing empty margins as originally designed, never replace them with a new landscape. Keep the same aspect ratio. No text, logo, watermark, border, added character, photorealism or panel layout.'
    }
    & $using:python $using:cli edit --model gpt-image-2 @images --prompt $prompt --size auto --quality high --output-format png --out $target *> (Join-Path $using:output "$($job.Key).log")
    [pscustomobject]@{ Key=$job.Key; ExitCode=$LASTEXITCODE; Exists=(Test-Path -LiteralPath $target) }
} -ThrottleLimit $Concurrency
$results | ConvertTo-Json | Set-Content (Join-Path $output 'generation-results.json') -Encoding utf8
$failures = @($results | Where-Object { $_.ExitCode -ne 0 -or -not $_.Exists })
if ($failures.Count) { throw "Generation failures: $($failures.Key -join ', ')" }
"Generated or reused $($jobs.Count) illustrations."
