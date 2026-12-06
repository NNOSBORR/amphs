# Stores a CSREP API key in the current user's Windows Credential Manager.
# Run interactively; the secret is never a command-line argument or a source file.
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class AmphsCsrepCredential {
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
    public struct Credential {
        public uint Flags, Type;
        public string TargetName, Comment;
        public System.Runtime.InteropServices.ComTypes.FILETIME LastWritten;
        public uint CredentialBlobSize;
        public IntPtr CredentialBlob;
        public uint Persist, AttributeCount;
        public IntPtr Attributes;
        public string TargetAlias, UserName;
    }
    [DllImport("advapi32.dll", EntryPoint="CredWriteW", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern bool Write(ref Credential credential, uint flags);
}
'@
$secret = Read-Host 'CSREP API key (hidden)' -AsSecureString
$plainPointer = [Runtime.InteropServices.Marshal]::SecureStringToGlobalAllocUnicode($secret)
$blob = [IntPtr]::Zero
$bytes = $null
try {
    $length = $secret.Length
    if ($length -lt 1 -or $length -gt 2048) { throw 'Invalid key length.' }
    $bytes = New-Object byte[] $length
    for ($i=0; $i -lt $length; $i++) {
        $code = [Runtime.InteropServices.Marshal]::ReadInt16($plainPointer, $i*2)
        if ($code -lt 33 -or $code -gt 126) { throw 'Key must contain printable ASCII without spaces.' }
        $bytes[$i] = [byte]$code
    }
    $blob = [Runtime.InteropServices.Marshal]::AllocHGlobal($length)
    [Runtime.InteropServices.Marshal]::Copy($bytes,0,$blob,$length)
    $credential = New-Object AmphsCsrepCredential+Credential
    $credential.Type=1
    $credential.TargetName='amphs/CSREP'
    $credential.UserName='CSREP API'
    $credential.CredentialBlobSize=$length
    $credential.CredentialBlob=$blob
    $credential.Persist=2
    if (-not [AmphsCsrepCredential]::Write([ref]$credential,0)) {
        throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error())
    }
    Write-Host 'CSREP key saved in Windows Credential Manager. Restart amphs to refresh cached results.'
} finally {
    if ($bytes) { [Array]::Clear($bytes,0,$bytes.Length) }
    if ($blob -ne [IntPtr]::Zero) {
        for ($i=0; $i -lt $secret.Length; $i++) { [Runtime.InteropServices.Marshal]::WriteByte($blob,$i,0) }
        [Runtime.InteropServices.Marshal]::FreeHGlobal($blob)
    }
    [Runtime.InteropServices.Marshal]::ZeroFreeGlobalAllocUnicode($plainPointer)
    $secret.Dispose()
}
