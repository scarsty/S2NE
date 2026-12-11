param([int]$Concurrency = 3)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$output = Join-Path $root 'S2NE\out\dr-ending-fullbody-redraw'
if (!$env:OPENAI_API_KEY -or !$env:OPENAI_BASE_URL -or !$env:S2NE_IMAGEGEN_CLI -or !$env:S2NE_IMAGEGEN_PYTHON) {
    throw 'Set OPENAI_API_KEY, OPENAI_BASE_URL, S2NE_IMAGEGEN_CLI and S2NE_IMAGEGEN_PYTHON externally.'
}
New-Item -ItemType Directory -Force (Join-Path $output 'raw') | Out-Null
$results = @(112,113,114,115,116,117,119) | ForEach-Object -Parallel {
    $id = $_
    $target = Join-Path $using:output "raw\$id.png"
    if (Test-Path -LiteralPath $target) { return }
    $prompt = 'Create a premium modern fantasy JRPG full-body ending character illustration. Image 1 is the authoritative character identity and pose reference. Image 2 is the authoritative art style reference: beautiful refined faces, elegant believable anatomy, richly detailed layered clothing, embroidery, leather, engraved metal and jewelry, natural hair and cinematic painterly lighting. Preserve the original identity, gender, species, hair and costume color identity, recognizable pose and equipment. Improve coordinated anatomy and tasteful costume craftsmanship. Exactly one character; retain wings if present. Keep the complete head, hair, hands, equipment and feet within the canvas with margins. No text, logos, watermark, panels, added characters or landscape. Uniform flat MAGENTA #ff00ff background including gaps between limbs for later cutout. Do not use magenta within the subject. Match original aspect ratio.'
    & $env:S2NE_IMAGEGEN_PYTHON $env:S2NE_IMAGEGEN_CLI edit --model gpt-image-2 --image (Join-Path $using:output "backup\$id.png") --image (Join-Path $using:root 'texture\opening\19.png') --prompt $prompt --size auto --quality high --output-format png --out $target *> (Join-Path $using:output "$id.log")
    [pscustomobject]@{Id=$id; ExitCode=$LASTEXITCODE; Exists=(Test-Path -LiteralPath $target)}
} -ThrottleLimit $Concurrency
$results | ConvertTo-Json | Set-Content (Join-Path $output 'generation-results.json') -Encoding utf8
if (@($results | Where-Object { $_.ExitCode -ne 0 -or !$_.Exists }).Count) { throw 'Generation failed; inspect local logs.' }
