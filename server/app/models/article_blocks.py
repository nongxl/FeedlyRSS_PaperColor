"""Article Content Blocks and Normalized Article Data Transfer Objects."""

from __future__ import annotations

from datetime import datetime, timezone
from typing import Annotated, Any, Dict, List, Literal, Optional, Union
from pydantic import BaseModel, Field


class BaseBlock(BaseModel):
    """Base class for structured article content blocks."""
    type: str


class ParagraphBlock(BaseBlock):
    type: Literal["paragraph"] = "paragraph"
    text: str


class HeadingBlock(BaseBlock):
    type: Literal["heading"] = "heading"
    level: int = Field(ge=1, le=6)
    text: str


class ImageBlock(BaseBlock):
    type: Literal["image"] = "image"
    src: str
    alt: Optional[str] = None
    caption: Optional[str] = None


class QuoteBlock(BaseBlock):
    type: Literal["quote"] = "quote"
    text: str
    author: Optional[str] = None


class ListBlock(BaseBlock):
    type: Literal["list"] = "list"
    ordered: bool = False
    items: List[str]


class CodeBlock(BaseBlock):
    type: Literal["code"] = "code"
    language: Optional[str] = None
    code: str


class LinkBlock(BaseBlock):
    type: Literal["link"] = "link"
    text: str
    url: str


class HorizontalRuleBlock(BaseBlock):
    type: Literal["horizontal_rule"] = "horizontal_rule"


class ExternalMediaBlock(BaseBlock):
    type: Literal["external_media"] = "external_media"
    media_type: str = "video"  # video, audio
    url: str
    title: Optional[str] = None


ContentBlock = Annotated[
    Union[
        ParagraphBlock,
        HeadingBlock,
        ImageBlock,
        QuoteBlock,
        ListBlock,
        CodeBlock,
        LinkBlock,
        HorizontalRuleBlock,
        ExternalMediaBlock,
    ],
    Field(discriminator="type"),
]


class NormalizedArticleDTO(BaseModel):
    """Unified Normalized Article payload structure."""
    id: int
    feed_id: int
    title: str
    subtitle: Optional[str] = None
    author: Optional[str] = None
    published_at: datetime
    updated_at: datetime
    canonical_url: str
    source_name: str
    categories: List[str] = Field(default_factory=list)
    summary: Optional[str] = None
    content_status: Literal["FULL", "SUMMARY", "FAILED", "RESTRICTED"] = "SUMMARY"
    content_blocks: List[ContentBlock] = Field(default_factory=list)
    word_count: int = 0
    estimated_reading_minutes: int = 1
    checksum: str = ""

