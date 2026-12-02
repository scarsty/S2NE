param([Parameter(Mandatory=$true)][string]$Save,[Parameter(Mandatory=$true)][string]$Executable,[switch]$Village)
$ErrorActionPreference='Stop'
$python=Get-Command python -CommandType Application -ErrorAction Stop
$arguments=@("$PSScriptRoot\check-campaign002-town-gate.py",'--save',$Save,'--executable',$Executable)
if($Village){$arguments+='--village'}
& $python.Source @arguments
if($LASTEXITCODE-ne0){throw "Python town gate regression failed (exit $LASTEXITCODE)"}
