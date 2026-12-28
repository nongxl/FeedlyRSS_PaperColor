"""Traditional-to-Simplified Chinese conversion helpers for PaperFeed."""

from __future__ import annotations

from typing import List, Optional

from app.models.article_blocks import ContentBlock, NormalizedArticleDTO

try:
    import zhconv
except ImportError:  # pragma: no cover - graceful fallback if optional dep missing
    zhconv = None


def to_simplified(text: Optional[str]) -> Optional[str]:
    """Convert Traditional Chinese text to Simplified Chinese (zh-cn)."""
    if not text or zhconv is None:
        return text
    return zhconv.convert(text, "zh-cn")


def convert_blocks_to_simplified(blocks: List[ContentBlock]) -> List[ContentBlock]:
    """Convert readable text fields in structured content blocks to Simplified Chinese."""
    if not blocks or zhconv is None:
        return blocks

    converted: List[ContentBlock] = []
    for blk in blocks:
        btype = getattr(blk, "type", "")
        if btype in ("paragraph", "heading"):
            converted.append(blk.model_copy(update={"text": to_simplified(blk.text) or ""}))
        elif btype == "quote":
            converted.append(
                blk.model_copy(
                    update={
                        "text": to_simplified(blk.text) or "",
                        "author": to_simplified(blk.author),
                    }
                )
            )
        elif btype == "list":
            items = [to_simplified(item) or "" for item in blk.items]
            converted.append(blk.model_copy(update={"items": items}))
        elif btype == "image":
            converted.append(
                blk.model_copy(
                    update={
                        "alt": to_simplified(blk.alt),
                        "caption": to_simplified(blk.caption),
                    }
                )
            )
        elif btype == "link":
            converted.append(blk.model_copy(update={"text": to_simplified(blk.text) or ""}))
        elif btype == "external_media":
            converted.append(blk.model_copy(update={"title": to_simplified(blk.title)}))
        else:
            # Preserve code blocks and horizontal_rule verbatim
            converted.append(blk)
    return converted


def normalize_article_to_simplified(dto: NormalizedArticleDTO) -> NormalizedArticleDTO:
    """Return a copy of NormalizedArticleDTO with Traditional Chinese converted to Simplified."""
    if zhconv is None:
        return dto
    return dto.model_copy(
        update={
            "title": to_simplified(dto.title) or dto.title,
            "subtitle": to_simplified(dto.subtitle),
            "author": to_simplified(dto.author),
            "source_name": to_simplified(dto.source_name) or dto.source_name,
            "summary": to_simplified(dto.summary),
            "content_blocks": convert_blocks_to_simplified(dto.content_blocks),
        }
    )

