"""Make the runtime Cheeky's tests compare DCS Control's build with (DcsStereoParity, DcsStereoRuntimeTests): Cheeky 0.5.4's
own release file with one shader corrected, the DLSS 5 decode (colours above paper white keep their hue). No package has it:
up to 0.8.1 the profiles without Quad Views ran the release's file.

Everything but the bytes of that one shader stays as released. The shader is the pinned source's DecodeMain with DCS
Control's UpgradeToneMap, the one the Quad Views build uses, taken from native/cheeky/source. It is compiled as upstream
compiles it (fxc, cs_5_1, /O3) and padded to the old one's size with a private-data part, so no offset in the file
moves.

The Vulkan copies of the shader in the file stay as they are: DCS is Direct3D 11.

Refuses to write anything unless the archive is the pinned one, the pinned source still compiles to the exact shader
bytes the file holds (once), and the result differs from the release in those bytes only.

    py -3 scripts/cheeky-stereo-runtime.py [output.dll]
"""
from pathlib import Path
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

root = Path(__file__).resolve().parent.parent
source = root / 'external/cheeky'
ours_codec = root / 'native/cheeky/source/src/nr_codec_shader.hpp'
archive = root / '.cache/packages/CheekyFoveatedDLSS-0.5.4-Standalone-release.zip'
archive_sha256 = 'd119a8edaacf0924fa748f6b7a2d13486baa39313e965a3eed6e385234f5116c'
runtime_sha256 = '69ce2e5d79a143580e089502cf776d4ac433923b10afcc2556eb027fd05d864e'
member = 'CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll'
output = Path(sys.argv[1]) if len(sys.argv) > 1 else root / 'artifacts/native/cheeky/bin/Release/stereo/CheekyFoveatedDLSSRuntime.dll'
pinned_revision = 'd6c18b2'
note = b'Modified by DCS Control: colours above paper white (GPL-3.0, scripts/cheeky-stereo-runtime.py)'
part_header = 12  # a part's offset in the container's table, its name and its size


def pinned(path):
    return subprocess.run(['git', '-C', str(source), 'show', f'HEAD:{path}'], check=True, capture_output=True).stdout.decode('utf-8')


def function(text):
    found = re.findall(r'^float3 UpgradeToneMap\(.*?^\}\n', text, re.S | re.M)
    if len(found) != 1:
        raise RuntimeError('nr_codec_shader.hpp: UpgradeToneMap was not found exactly once')
    return found[0]


def fxc():
    kits = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / 'Windows Kits/10/bin'
    found = sorted(kits.glob('10.*/x64/fxc.exe'),
        key=lambda path: tuple(int(part) for part in path.parent.parent.name.split('.') if part.isdigit()))
    if not found:
        raise RuntimeError('fxc.exe (Windows 10/11 SDK) not found')
    return found[-1]


def compile_decode(hlsl, private=None):
    with tempfile.TemporaryDirectory() as directory:
        text, code, data = (Path(directory) / name for name in ('decode.hlsl', 'decode.cso', 'private.bin'))
        text.write_text(hlsl, encoding='utf-8')
        options = []
        if private is not None:
            data.write_bytes(private)
            options = ['/setprivate', str(data)]
        done = subprocess.run([str(fxc()), '/nologo', '/O3', '/T', 'cs_5_1', '/E', 'DecodeMain', *options, '/Fo', str(code), str(text)],
            capture_output=True, text=True)
        if done.returncode != 0:
            raise RuntimeError('The decode shader did not compile:\n' + done.stdout + done.stderr)
        return code.read_bytes()


def main():
    if not archive.is_file():
        raise RuntimeError(f'{archive} is missing: run scripts/fetch-integrations.ps1')
    if hashlib.sha256(archive.read_bytes()).hexdigest() != archive_sha256:
        raise RuntimeError('The Cheeky archive is not the pinned one (digest mismatch)')
    with zipfile.ZipFile(archive) as package:
        names = [name for name in package.namelist() if name.replace('\\', '/') == member]
        if len(names) != 1:
            raise RuntimeError(f'The Cheeky archive does not hold {member} once')
        release = package.read(names[0])
    if hashlib.sha256(release).hexdigest() != runtime_sha256:
        raise RuntimeError('The archive\'s runtime is not the known one')
    revision = subprocess.run(['git', '-C', str(source), 'rev-parse', 'HEAD'], check=True, capture_output=True, text=True).stdout
    if not revision.startswith(pinned_revision):
        raise RuntimeError(f'external/cheeky is not at the pinned revision {pinned_revision}')

    hlsl = re.search(r'\bnr_codec_shader\[\]\s*=\s*R"\((.*?)\)";', pinned('src/nr_codec_shader.hpp'), re.S).group(1)
    old = compile_decode(hlsl)
    if release.count(old) != 1:
        raise RuntimeError('The pinned source does not compile to the decode shader the runtime holds (another fxc?)')
    ours = function(ours_codec.read_text(encoding='utf-8'))
    if 'DCS Control' not in ours:
        raise RuntimeError(f'{ours_codec}: UpgradeToneMap does not carry DCS Control\'s change')
    corrected = hlsl.replace(function(hlsl), ours)
    room = len(old) - len(compile_decode(corrected)) - part_header
    if room < len(note):
        raise RuntimeError(f'The corrected shader does not fit in the {len(old)} bytes of the old one')
    new = compile_decode(corrected, note.ljust(room, b'\0'))
    if len(new) != len(old) or struct.unpack_from('<I', new, 24)[0] != len(old):
        raise RuntimeError('The corrected shader is not as long as the old one')

    at = release.index(old)
    result = release[:at] + new + release[at + len(old):]
    if len(result) != len(release) or result[:at] != release[:at] or result[at + len(old):] != release[at + len(old):]:
        raise RuntimeError('The result differs from the release outside the shader')
    output.parent.mkdir(parents=True, exist_ok=True)
    if not output.is_file() or output.read_bytes() != result:
        output.write_bytes(result)
    print(f'{output}: {len(new)} bytes of the decode shader at {at} corrected, {len(result) - len(new):,} as released; '
          f'SHA-256 {hashlib.sha256(result).hexdigest()}')


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f'cheeky-stereo-runtime.py: {error}')
