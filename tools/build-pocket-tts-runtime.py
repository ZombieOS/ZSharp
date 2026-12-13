"""Stage the official portable Pocket TTS runtime and public English model."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import hashlib
from pathlib import Path
import shutil
import tarfile
import tempfile
import urllib.error
import urllib.parse
import urllib.request
import zipfile


RELEASE = "v4.0.1"
RELEASE_URL = f"https://github.com/kyutai-labs/pocket-tts/releases/download/{RELEASE}"
WEIGHTS_REPOSITORY = "https://huggingface.co/kyutai/pocket-tts-without-voice-cloning"
WEIGHTS_REVISION = "e7205b6ee50e654a5ea19f0e9df2b0813b05e921"
TOKENIZER_REVISION = "00eac05ed3d16bdc3f6b5d598874019c34a89214"
CONFIG_URL = "https://raw.githubusercontent.com/kyutai-labs/pocket-tts/v3.3.0/pocket_tts/config/english.yaml"
ATTRIBUTION = f"""Pocket TTS portable inference runtime by Kyutai Labs
Source and release: https://github.com/kyutai-labs/pocket-tts/releases/tag/{RELEASE}
Pocket TTS source code is licensed under MIT. LICENSE.txt is from the upstream binary archive.
Rust sources and dependencies: https://github.com/kyutai-labs/pocket-tts/tree/{RELEASE}/rust

English September 2026 Pocket TTS public inference weights and tokenizer by Kyutai Labs
Source and model usage terms: {WEIGHTS_REPOSITORY}
Weights revision: {WEIGHTS_REVISION}
Tokenizer revision: {TOKENIZER_REVISION}
License: CC BY 4.0, https://creativecommons.org/licenses/by/4.0/ (see CC-BY-4.0.txt).
The weights and tokenizer are unchanged. Kyutai disabled the audio encoder in these weights.
Z# adjusted the v3.3.0 English model configuration to load the bundled local assets.
Original configuration: {CONFIG_URL}
"""


@dataclass(frozen=True)
class Asset:
    url: str
    size: int
    sha256: str


@dataclass(frozen=True)
class Runtime:
    archive: Asset
    executable: str
    sha256: str


RUNTIMES = {
    "windows-x86_64": Runtime(Asset(
        f"{RELEASE_URL}/pocket-tts-3.3.0-x86_64-pc-windows-msvc.zip", 7_914_990,
        "98753041f2e65744b989776f87bccb93f1f574a08afe1890c5427ec94cd6309c"),
        "pocket-tts.exe", "813cabfc2f8fc7a4e5310deda6025426b3164610dd9f3c3098a6078e5cc1895a"),
    "linux-x86_64": Runtime(Asset(
        f"{RELEASE_URL}/pocket-tts-3.3.0-x86_64-unknown-linux-gnu.tar.gz", 8_641_335,
        "9abff0aa138a804e44052952d8c3bdaae247fb267ca8f4b83fe178897d1a0559"),
        "pocket-tts", "3bb8962b52b04be0144fba2ac01f4a9f2b390337649d7b2460b722f1830f4c51"),
}
WEIGHTS = Asset(
    f"{WEIGHTS_REPOSITORY}/resolve/{WEIGHTS_REVISION}/languages/english/model.safetensors",
    219_029_196, "916ccd2686e9311cb40054893a3c4284393d658825ffc714a276f3e9b152344f")
TOKENIZER = Asset(
    f"{WEIGHTS_REPOSITORY}/resolve/{TOKENIZER_REVISION}/languages/english/tokenizer.json",
    245_020, "f498428e1eafee50492f7be13dc9bfafcfc12e508cd0eb1b01c92ecd5d8c6687")
CONFIG = Asset(CONFIG_URL, 1544, "1b06236b6a4405a4010c731da097745c23d3d5c543e712e31086b6293fd1124a")
CC_LICENSE = Asset("https://raw.githubusercontent.com/spdx/license-list-data/v3.25.0/text/CC-BY-4.0.txt",
                   17_023, "d557539df68e771cc1eedcc91d13f70fca930e508d11eedcafa4b15db49e3744")
BLOCK_SIZE = 1024 * 1024


class PublicAssetRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, request, response, code, message, headers, new_url):
        location = urllib.parse.urlsplit(new_url)
        host = location.hostname or ""
        if (location.scheme != "https" or location.username is not None or not (
                host in ("github.com", "huggingface.co", "raw.githubusercontent.com",
                         "release-assets.githubusercontent.com", "objects.githubusercontent.com")
                or host.endswith(".hf.co"))):
            raise ValueError("Unexpected redirect while downloading a Pocket TTS release asset.")
        return super().redirect_request(request, response, code, message, headers, new_url)


def download(asset: Asset, destination: Path) -> None:
    opener = urllib.request.build_opener(PublicAssetRedirect())
    digest = hashlib.sha256()
    received = 0
    request = urllib.request.Request(asset.url, headers={"User-Agent": "ZSharp-PocketTTS-Build/1.0"})
    print(f"Downloading {destination.name} ({asset.size:,} bytes)", flush=True)
    try:
        with opener.open(request, timeout=45) as source, destination.open("xb") as output:
            for block in iter(lambda: source.read(BLOCK_SIZE), b""):
                received += len(block)
                if received > asset.size:
                    raise ValueError(f"Unexpected download size for {destination.name}.")
                digest.update(block)
                output.write(block)
    except urllib.error.URLError as exception:
        raise ValueError(f"Could not download {destination.name} from {request.host}: {exception.reason}") from exception
    if received != asset.size or digest.hexdigest() != asset.sha256:
        raise ValueError(f"Size or SHA256 verification failed for {destination.name}.")


def sha256(file: Path) -> str:
    digest = hashlib.sha256()
    with file.open("rb") as stream:
        for block in iter(lambda: stream.read(BLOCK_SIZE), b""):
            digest.update(block)
    return digest.hexdigest()


def extract_runtime(runtime: Runtime, archive: Path, bundle: Path) -> None:
    suffix = ".zip" if archive.suffix == ".zip" else ".tar.gz"
    release_directory = archive.name.removesuffix(suffix)
    files = {runtime.executable: runtime.executable, "LICENSE": "LICENSE.txt"}
    if suffix == ".zip":
        with zipfile.ZipFile(archive) as release:
            for source, target in files.items():
                with release.open(f"{release_directory}/{source}") as stream, (bundle / target).open("xb") as output:
                    shutil.copyfileobj(stream, output)
    else:
        with tarfile.open(archive, "r:gz") as release:
            for source, target in files.items():
                member = release.getmember(f"{release_directory}/{source}")
                if not member.isfile():
                    raise ValueError(f"Pocket TTS release entry {source} is not a regular file.")
                with release.extractfile(member) as stream, (bundle / target).open("xb") as output:
                    shutil.copyfileobj(stream, output)
    binary = bundle / runtime.executable
    if sha256(binary) != runtime.sha256:
        raise ValueError("SHA256 verification failed for the extracted Pocket TTS executable.")
    binary.chmod(0o755)


def local_config(source: Path) -> str:
    paths = {"weights_path": "model.safetensors", "tokenizer_path": "tokenizer.json"}
    lines = []
    for line in source.read_text(encoding="utf-8").splitlines():
        key, _, _ = line.lstrip().partition(":")
        if key == "weights_path_without_voice_cloning":
            continue
        if key in paths:
            indentation = line[:len(line) - len(line.lstrip())]
            line = f"{indentation}{key}: {paths[key]}"
        lines.append(line)
    return "\n".join(lines) + "\n"


def build(target: str, output: Path) -> None:
    if output.exists() or output.is_symlink():
        raise ValueError("Output directory already exists. Choose a new directory for this bundle.")
    runtime = RUNTIMES[target]
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".pocket-tts-build-", dir=output.parent) as temporary:
        staging = Path(temporary)
        bundle = staging / "runtime"
        bundle.mkdir()
        archive = staging / runtime.archive.url.rsplit("/", 1)[-1]
        download(runtime.archive, archive)
        extract_runtime(runtime, archive, bundle)
        download(WEIGHTS, bundle / "model.safetensors")
        download(TOKENIZER, bundle / "tokenizer.json")
        config = staging / "english.yaml"
        download(CONFIG, config)
        (bundle / "model.yaml").write_text(local_config(config), encoding="utf-8", newline="\n")
        download(CC_LICENSE, bundle / "CC-BY-4.0.txt")
        (bundle / "ATTRIBUTION.txt").write_text(ATTRIBUTION, encoding="utf-8", newline="\n")
        checksums = "".join(f"{sha256(file)}  {file.name}\n" for file in sorted(bundle.iterdir()))
        (bundle / "SHA256SUMS.txt").write_text(checksums, encoding="utf-8", newline="\n")
        if output.exists() or output.is_symlink():
            raise ValueError("Output directory was created while building. Choose a new directory.")
        bundle.rename(output)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=RUNTIMES, required=True)
    parser.add_argument("--output", type=Path, required=True,
                        help="new directory, for example Voice/PocketTTS/windows-x86_64")
    arguments = parser.parse_args()
    output = arguments.output.expanduser().absolute()
    try:
        build(arguments.target, output)
    except (OSError, ValueError, tarfile.TarError, zipfile.BadZipFile) as exception:
        parser.exit(1, f"Pocket TTS bundle could not be built: {exception}\n")
    print(f"Created verified Pocket TTS bundle for {arguments.target} at {output}")


if __name__ == "__main__":
    main()
