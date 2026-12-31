$ErrorActionPreference = 'Continue'
$dir = "$env:RUNNER_TEMP\cable"
Invoke-WebRequest https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack43.zip -OutFile "$dir.zip"
Expand-Archive "$dir.zip" $dir -Force
$cert = (Get-AuthenticodeSignature "$dir\vbaudio_cable64_win7.cat").SignerCertificate
"signed by $($cert.Subject)"
$store = New-Object System.Security.Cryptography.X509Certificates.X509Store 'TrustedPublisher', 'LocalMachine'
$store.Open('ReadWrite'); $store.Add($cert); $store.Close()
Start-Service Audiosrv
Start-Process "$dir\VBCABLE_Setup_x64.exe" -ArgumentList '-i', '-h' -Wait
Start-Sleep 5
Get-PnpDevice -Class AudioEndpoint, MEDIA -ErrorAction SilentlyContinue | Format-Table Status, FriendlyName | Out-String
exit 0
