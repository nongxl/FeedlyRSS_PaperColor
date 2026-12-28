"""Reading Time and Word Count Estimation Module."""

from __future__ import annotations

import math
import re
from typing import List, Tuple
from app.models.article_blocks import ContentBlock, ImageBlock, ParagraphBlock, HeadingBlock, QuoteBlock, ListBlock, CodeBlock

# Unicode ranges for CJK Unified Ideographs, Hiragana, Katakana, Hangul
CJK_REGEX = re.compile(
    r"[\u4e00-\u9fff\u3400-\u4dbf\uf900-\ufaff\u3040-\u309f\u30a0-\u30ff\uac00-\ud7af]"
)
WORD_SPLIT_REGEX = re.compile(r"[a-zA-Z0-9_\-]+")


def calculate_article_stats(
    blocks: List[ContentBlock],
    cjk_words_per_minute: int = 350,
    latin_words_per_minute: int = 220,
) -> Tuple[int, int]:
    """Calculate total word count and estimated reading minutes from content blocks.

    Returns:
        (total_word_count, estimated_reading_minutes)
    """
    total_cjk_chars = 0
    total_latin_words = 0
    image_count = 0

    for block in blocks:
        if isinstance(block, ImageBlock):
            image_count += 1
            continue

        text = ""
        if isinstance(block, (ParagraphBlock, HeadingBlock, QuoteBlock)):
            text = block.text
        elif isinstance(block, ListBlock):
            text = " ".join(block.items)
        elif isinstance(block, CodeBlock):
            text = block.code

        if not text:
            continue

        # 1. Count CJK characters
        cjk_chars = len(CJK_REGEX.findall(text))
        total_cjk_chars += cjk_chars

        # 2. Remove CJK and count remaining Latin/alphanumeric words
        non_cjk_text = CJK_REGEX.sub(" ", text)
        latin_words = len(WORD_SPLIT_REGEX.findall(non_cjk_text))
        total_latin_words += latin_words

    total_words = total_cjk_chars + total_latin_words

    # Calculate reading minutes
    cjk_minutes = total_cjk_chars / max(1, cjk_words_per_minute)
    latin_minutes = total_latin_words / max(1, latin_words_per_minute)
    image_minutes = (image_count * 12) / 60.0  # 12 seconds per image

    total_minutes = cjk_minutes + latin_minutes + image_minutes
    # At least 1 minute if there is any content, otherwise 1 minute default
    estimated_minutes = max(1, math.ceil(total_minutes))

    return total_words, estimated_minutes

