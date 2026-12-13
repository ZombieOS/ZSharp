"""Export a saved Z# clone for the offline Pocket TTS inference bundle.

The source must come from the pinned Pocket TTS 3.3.0 English cloning model.
Only use voice conditioning you have permission to distribute. This exporter
reads the saved voice, not the original reference recording. It needs neither
Pocket TTS nor model weights.
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import os
from pathlib import Path
import sys
import tempfile


BACKEND_VERSION = "3.3.0"
# The runtime's canonical fingerprint for the public v3.3.0 English config
# with the SHA-256s of its official cloning weights and tokenizer substituted
# for their paths. The weights themselves are not needed to verify a voice.
# https://github.com/kyutai-labs/pocket-tts/blob/3dbee45d343d7dddd0d105468d17f8dcba14db3e/pocket_tts/config/english.yaml
# https://huggingface.co/api/models/kyutai/pocket-tts/revision/983151f13aaeab1b13c1e5e3c2c383d49a9edf3f?blobs=true
CLONE_MODEL_FINGERPRINT = "66438922419f7eb60380710aee21a26a6390160b3e0a186c958548b7d5c74bd0"
# Matching September inference weights from Kyutai's non-cloning distribution.
INFERENCE_MODEL_SHA256 = "916ccd2686e9311cb40054893a3c4284393d658825ffc714a276f3e9b152344f"

sys.dont_write_bytecode = True
helper_path = Path(__file__).resolve().parents[1] / "native/python/zsharp_voice.py"
helper_spec = importlib.util.spec_from_file_location("zsharp_voice_export", helper_path)
helper = importlib.util.module_from_spec(helper_spec)
helper_spec.loader.exec_module(helper)


def export_voice(source: Path, destination: Path) -> None:
    if source.suffix.lower() != ".zvoice" or destination.suffix.lower() != ".zvoice":
        raise ValueError("Both paths must name a .zvoice file.")

    document, _ = helper._voice_document(source)
    if (document["type"] != "clone" or document.get("backendVersion") != BACKEND_VERSION
            or document.get("modelFingerprint") != CLONE_MODEL_FINGERPRINT):
        raise ValueError("Export requires a clone made with the official Pocket TTS 3.3.0 September English model.")
    if document.get("pitch", 100) != 100 or document.get("speed", 100) != 100:
        raise ValueError("Export requires pitch and speed of 100. The offline bundle supports volume adjustment.")

    conditioning = document["conditioning"]
    exported = {
        "format": "ZVOICE",
        "version": helper.FORMAT_VERSION,
        "type": "exported",
        "backend": "pocket-tts",
        "backendVersion": BACKEND_VERSION,
        "inferenceModelSha256": INFERENCE_MODEL_SHA256,
        "pitch": 100,
        "speed": 100,
        "volume": document.get("volume", 100),
        "conditioning": {key: conditioning[key] for key in ("encoding", "sha256", "data")},
    }

    # Publish a complete file without replacing an existing voice. On Windows
    # rename is exclusive; on POSIX hard-linking has the same property.
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", newline="\n",
                                         dir=destination.parent, prefix=".voice-export-",
                                         delete=False) as stream:
            temporary = Path(stream.name)
            json.dump(exported, stream, separators=(",", ":"))
            stream.write("\n")
        if os.name == "nt":
            temporary.rename(destination.absolute())
        else:
            os.link(temporary, destination)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="saved .zvoice from the official 3.3.0 cloning model")
    parser.add_argument("destination", type=Path, help="new .zvoice to distribute with the app")
    arguments = parser.parse_args()
    try:
        export_voice(arguments.source, arguments.destination)
    except FileExistsError:
        parser.exit(1, "Pocket TTS voice export failed: the destination already exists.\n")
    except (ValueError, OSError, OverflowError, RecursionError) as exception:
        parser.exit(1, f"Pocket TTS voice export failed: {exception}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
