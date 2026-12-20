"""edge-tts wrapper for the parent-message server (Python 3.7 compatible)."""

import asyncio
import os

import edge_tts


DEFAULT_VOICE = "zh-CN-XiaoxiaoNeural"
DEFAULT_PREFIX = "你有新留言："
DEFAULT_TIMEOUT = 60.0


async def synthesize_mp3(text, dest_path, voice=DEFAULT_VOICE, timeout=DEFAULT_TIMEOUT):
    """Synthesize ``text`` into ``dest_path`` atomically; raises on failure."""
    if not text or not text.strip():
        raise ValueError("empty TTS text")
    tmp_path = dest_path + ".tmp"
    try:
        communicate = edge_tts.Communicate(text, voice)
        await asyncio.wait_for(communicate.save(tmp_path), timeout=timeout)
        if not os.path.isfile(tmp_path) or os.path.getsize(tmp_path) == 0:
            raise RuntimeError("edge-tts returned empty audio")
        os.replace(tmp_path, dest_path)
    except Exception:
        try:
            if os.path.exists(tmp_path):
                os.remove(tmp_path)
        except OSError:
            pass
        raise
