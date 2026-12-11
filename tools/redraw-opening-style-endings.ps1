param([int]$Concurrency = 3)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$output = Join-Path $root 'S2NE\out\opening-style-endings'
New-Item -ItemType Directory -Force (Join-Path $output 'raw') | Out-Null
$jobs = @()
foreach ($domain in @('ne', 'dr')) {
    $relative = 'texture\ending'
    if ($domain -eq 'dr') { $relative = 'dr\texture\ending' }
    foreach ($image in Get-ChildItem (Join-Path $root $relative) -Filter *.png -File) {
        $original = Join-Path $root "S2NE\out\art-refinement\backup\$relative\$($image.Name)"
        $jobs += [pscustomobject]@{ Key="$domain-ending-$($image.BaseName)"; Source=$original; Kind='ending' }
    }
}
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
    $prompt = 'Create a substantially reimagined premium modern fantasy JRPG ending illustration. Image 1 specifies the story, subjects, recognizable identities, hair colors, clothing color identities, setting and framing. Image 2 is the authoritative ART STYLE reference: modern beautiful character design, refined attractive faces, elegant anatomy, intricate layered costumes, embroidered fabric, richly detailed leather straps and buckles, engraved metal and jewelry, flowing natural hair, dramatic cinematic light, painterly richly textured fantasy key visual. More creative freedom than a restoration: redesign costume craftsmanship with much richer tasteful detail, improve facial beauty, freely adjust limbs and gestures to natural coordinated graceful poses, believable hands, anatomy and balance. Preserve identity and story, number of characters, original camera intent and whole figures. Do not copy the cover composition or introduce the cover characters into unrelated scenes. No text, lettering, logos, watermark or UI. Keep aspect ratio and original empty framing margins. For landscape-only scenes, retain geography and viewpoint while creating an exquisite detailed atmospheric landscape. For character-only images with black backgrounds retain a dark black backdrop and restrained original colored aura, not a new landscape.'
    if ($job.Key -eq 'dr-ending-29') {
        $prompt += ' IMPORTANT identity correction: the small LEFT red-clothed male rider in image 1 is actually BAI ZHICHAO, the BLUE-HAIRED young male swordsman in the FOREGROUND of cover image 2, NOT the long-haired rear character. Give this left rider the cover hero blue-black hair, handsome youthful face, navy layered tunic, ornate leather armor, gold-edged engraved shoulder protection, belts, gloves and flowing crimson cape. He remains seated on his horse at left; keep the dramatic rearing horse and cropped dark-cloaked figure at right. Do not paste a second cover scene.'
    }
    if ($job.Key -eq 'ne-ending-28') {
        $prompt += ' This is the FEMALE heroine, a beautiful adult woman with feminine face and anatomy, not a male dancer. Exactly two arms and two hands: one raised hand gripping ONE curved single-edged sword, the other arm extended sideways. Exactly two legs, graceful natural dance pose, clear shoulder and hip connections, no extra hands or overlapping arms behind the head.'
    }
    if ($job.Key -eq 'dr-ending-34') {
        $prompt = 'Image 1 is a deliberately anonymous SHADOW SILHOUETTE ending scene. Reimagine its dramatic graphic lighting and architectural depth with premium fantasy visual quality inspired by image 2, but EVERY HUMAN FIGURE MUST REMAIN A COMPLETELY FEATURELESS SOLID BLACK SHADOW. Absolutely no faces, eyes, skin, hair strands, clothing, armor, weapons detail, colored rim details or rendered people inside the silhouettes. Preserve original figure count, positions, anonymous silhouette outlines and original black-white-gold architecture composition. Natural coordinated silhouette posture. Bright backlighting and refined gold background architecture only. Retain empty framing margins and aspect ratio. No text, logo or cover characters.'
    }
    if ($job.Key -in @('ne-ending-35','ne-ending-38','ne-ending-39')) {
        $prompt += ' IMPORTANT output is a full-body CHARACTER CUTOUT: uniform flat MAGENTA #ff00ff outside the character and in gaps between limbs for removal, no scene, ground, shadow or glow. Keep complete head, hair, weapon, cloak, hands and feet inside canvas with margins. Never use magenta within the subject.'
    }
    if ($job.Key -eq 'dr-ending-35') {
        $prompt += ' Preserve the intentional BLUE/CYAN monochrome face and long blue hair with black shadows and bright white highlights against the symbolic RED abstract background; no natural skin colors or orange flames. Apply modern beautiful face and rich costume detailing within that dramatic symbolic palette.'
    }
    & $using:python $using:cli edit --model gpt-image-2 --image $job.Source --image (Join-Path $using:root 'texture\opening\19.png') --prompt $prompt --size auto --quality high --output-format png --out $target *> (Join-Path $using:output "$($job.Key).log")
    [pscustomobject]@{ Key=$job.Key; ExitCode=$LASTEXITCODE; Exists=(Test-Path -LiteralPath $target) }
} -ThrottleLimit $Concurrency
$results | ConvertTo-Json | Set-Content (Join-Path $output 'generation-results.json') -Encoding utf8
if (@($results | Where-Object { $_.ExitCode -ne 0 -or -not $_.Exists }).Count) { throw 'Ending generation failed; inspect individual logs.' }
"Generated or reused $($jobs.Count) opening-style endings."
