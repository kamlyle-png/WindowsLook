param([Parameter(Mandatory=$true)][string]$ArcFaceOnnx)
$ErrorActionPreference='Stop'
Set-Location -LiteralPath $PSScriptRoot
New-Item -ItemType Directory models -Force | Out-Null
$source=(Resolve-Path -LiteralPath $ArcFaceOnnx).Path
if((Get-Item $source).Length -lt 1000000){throw 'Expected the original w600k_mbf.onnx model.'}
$dest=Join-Path $PSScriptRoot 'models\w600k_mbf.onnx'
if($source -ne $dest){Copy-Item -LiteralPath $source -Destination $dest -Force}
function Fetch([string]$url,[string]$file,[string]$hash=''){
 $target=Join-Path $PSScriptRoot "models\$file"
 if(!(Test-Path $target)){Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile "$target.part";Move-Item "$target.part" $target -Force}
 if((Get-Item $target).Length -lt 100000){throw "Incomplete model: $file"}
 if($hash -and (Get-FileHash -LiteralPath $target -Algorithm SHA384).Hash -ne $hash){throw "Model hash mismatch: $file. Delete it and retry."}
 Get-FileHash -LiteralPath $target -Algorithm SHA256
}
Fetch 'https://storage.openvinotoolkit.org/repositories/open_model_zoo/public/2022.1/anti-spoof-mn3/anti-spoof-mn3.onnx' 'anti-spoof-mn3.onnx' '6de4534964b723397b3e8c995cadcf43bc007cc2f9930b95ae25f76adccece5d1d4d058d0b15117b9e4a9f758424f92a'
Fetch 'https://huggingface.co/opencv/opencv_zoo/resolve/d4938dfc9d4ec5d098bfa33e98b3f3345a236586/models/face_detection_yunet/face_detection_yunet_2023mar.onnx' 'face_detection_yunet_2023mar.onnx'
Get-FileHash -LiteralPath $dest -Algorithm SHA256
