param([Parameter(Mandatory)][string]$DllPath,[string]$SanitizerRuntimePath='')
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
# CTest inherits the PowerShell 7 module search path, unlike PowerShell's
# direct Windows PowerShell invocation. Bind the tested host's own module.
Import-Module (Join-Path $PSHOME 'Modules\Microsoft.PowerShell.Utility') -ErrorAction Stop
if(-not [string]::IsNullOrWhiteSpace($SanitizerRuntimePath)){
    # Test-only compiler runtime. The production DLL loader deliberately does
    # not search PATH, and packaged production binaries never use this seam.
    $runtime=Get-Item -LiteralPath $SanitizerRuntimePath
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class YTecBridgeInteropSanitizer {
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
 public static extern IntPtr LoadLibraryExW(string path,IntPtr file,uint flags);
}
'@
    $runtimeHandle=[YTecBridgeInteropSanitizer]::LoadLibraryExW($runtime.FullName,[IntPtr]::Zero,0x100 -bor 0x800)
    if($runtimeHandle -eq [IntPtr]::Zero){throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error(),'Load compiler sanitizer runtime for interop test')}
}
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'New-WinPEAppValidationMedia.ps1'),[ref]$tokens,[ref]$errors)
if($errors.Count -ne 0){throw 'MediaBuilder source does not parse'}
$functions=@($ast.FindAll({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'New-YtecResidentBridge'},$true))
if($functions.Count -ne 1){throw 'Exactly one production bridge binding function required'}
. ([scriptblock]::Create($functions[0].Extent.Text))
$file=Get-Item -LiteralPath $DllPath
$digest=(Get-FileHash -LiteralPath $DllPath -Algorithm SHA256).Hash
$bound=New-YtecResidentBridge -Path $file.FullName -Bytes $file.Length -Sha256 $digest
if(-not $bound.IsBound){throw 'Actual pinned DLL must bind its real v2 create/v1 query/close exports'}
foreach($change in @(@{Bytes=$file.Length+1;Hash=$digest},@{Bytes=$file.Length;Hash=('0'*64)})){
    $rejected=$false
    try{$null=New-YtecResidentBridge -Path $file.FullName -Bytes $change.Bytes -Sha256 $change.Hash}catch{$rejected=$true}
    if(-not $rejected){throw 'Altered native bridge identity must be rejected before loading'}
}
$invalid=@(
 @{Intent=1;Ids='';Manufacturer='';Profile=0;Media='ad0cae59-d03c-4ee8-aa17-80d8c4aa7279'},
 @{Intent=0;Ids='lost';Manufacturer='';Profile=0;Media='ad0cae59-d03c-4ee8-aa17-80d8c4aa7279'},
 @{Intent=2;Ids='mfg';Manufacturer='';Profile=0;Media='ad0cae59-d03c-4ee8-aa17-80d8c4aa7279'},
 @{Intent=1;Ids="same`nsame";Manufacturer='';Profile=0;Media='ad0cae59-d03c-4ee8-aa17-80d8c4aa7279'},
 @{Intent=4;Ids='x';Manufacturer='';Profile=0;Media='ad0cae59-d03c-4ee8-aa17-80d8c4aa7279'},
 @{Intent=0;Ids='';Manufacturer='';Profile=2;Media='ad0cae59-d03c-4ee8-aa17-80d8c4aa7279'},
 @{Intent=0;Ids='';Manufacturer='';Profile=0;Media='not-a-guid'}
)
foreach($request in $invalid){
 $rejected=$false
 try{$bound.Build('C:\YTec-Interop-Invalid-Must-Not-Create','C:\YTec-Unverified-ADK','C:\YTec-Unverified-Package',
     $request.Manufacturer,[uint32]$request.Intent,$request.Ids,[uint32]$request.Profile,$request.Media)}
 catch{if($_.Exception.InnerException -is [ArgumentException]){$rejected=$true}else{throw}}
 if(-not $rejected){throw 'Invalid/lost typed selection must stop before native work'}
}
$testRoot=Join-Path ([IO.Path]::GetTempPath()) ('YTec-Interop-No-Create-'+[Guid]::NewGuid().ToString('N'))
$testInputs=Join-Path ([IO.Path]::GetTempPath()) ('YTec-Interop-No-Inputs-'+[Guid]::NewGuid().ToString('N'))
$nativeRejected=$false
try{$bound.Build($testRoot,$testInputs,$testInputs,'',0,'',0,'ad0cae59-d03c-4ee8-aa17-80d8c4aa7279')}
catch{if($_.Exception.InnerException -is [ComponentModel.Win32Exception] -and $_.Exception.InnerException.NativeErrorCode -in @(2,3)){$nativeRejected=$true}else{throw}}
if(-not $nativeRejected -or (Test-Path -LiteralPath $testRoot)){throw 'Actual marshaled v2 API must reject nonexistent pinned payload before output creation'}
$retried=$false
try{$bound.Build($testRoot,$testInputs,$testInputs,'',0,'',0,'ad0cae59-d03c-4ee8-aa17-80d8c4aa7279')}
catch{if($_.Exception.InnerException -is [InvalidOperationException]){$retried=$true}else{throw}}
if(-not $retried){throw 'A native attempted build must never be silently retried'}
$closedBeforeReady=$false
try{$bound.CloseAfterConsumers()}catch{if($_.Exception.InnerException -is [InvalidOperationException]){$closedBeforeReady=$true}else{throw}}
if(-not $closedBeforeReady -or $bound.IsReady){throw 'Incomplete/failed native state cannot enter normal release'}
$encoded=[Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes("`$ProgressPreference='SilentlyContinue'; Start-Sleep -Milliseconds 150; [Console]::Write('exact consumer output'); [Console]::Error.Write('exact consumer error'); exit 17"))
$clock=[Diagnostics.Stopwatch]::StartNew()
$child=[YTec.Rescue.NativeChild]::Run((Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'),
    [string[]]@('-NoLogo','-NoProfile','-NonInteractive','-OutputFormat','Text','-EncodedCommand',$encoded))
$clock.Stop()
if(-not $child.Terminal -or -not [YTec.Rescue.NativeChild]::AllTerminal -or $child.ExitCode -ne 17 -or
    $child.StandardOutput -cne 'exact consumer output' -or $child.StandardError -cne 'exact consumer error' -or $clock.ElapsedMilliseconds -lt 150){
 throw ('Original consumer terminal/output mismatch: '+([ordered]@{Terminal=$child.Terminal;AllTerminal=[YTec.Rescue.NativeChild]::AllTerminal;Exit=$child.ExitCode;Out=$child.StandardOutput;Err=$child.StandardError;Milliseconds=$clock.ElapsedMilliseconds}|ConvertTo-Json -Compress))
}
'PASS: production managed binding verifies actual DLL identity and fixed ABI exports'
