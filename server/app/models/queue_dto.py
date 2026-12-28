"""Data Transfer Objects and Enums for Phase 4 Reading Queue."""

from __future__ import annotations

from datetime import datetime
from enum import Enum
from typing import List, Literal, Optional
from pydantic import BaseModel, Field


class ReadingStateEnum(str, Enum):
    NEW = "NEW"
    IN_PROGRESS = "IN_PROGRESS"
    READ = "READ"
    SAVED = "SAVED"
    DISMISSED = "DISMISSED"


class ContentPoolEnum(str, Enum):
    FRESH = "fresh"
    BACKLOG = "backlog"
    ARCHIVE = "archive"


class QueueItemDTO(BaseModel):
    article_id: int
    title: str
    feed_title: str
    feed_id: int
    category: Optional[str] = None
    author: Optional[str] = None
    published_at: datetime
    queue_type: Literal["fresh", "backlog", "archive"] = "fresh"
    estimated_reading_minutes: int = 1
    priority: int = 0
    reading_state: str = "NEW"
    progress: float = 0.0
    is_saved: bool = False
    summary: Optional[str] = None


class InventorySummaryDTO(BaseModel):
    total_reading_minutes: int
    target_minutes: int
    total_articles: int
    fresh_count: int
    fresh_minutes: int
    backlog_count: int
    backlog_minutes: int
    is_low_inventory: bool
    status: Literal["sufficient", "low_replenished", "depleted"]


class QueueManifestDTO(BaseModel):
    device_id: int
    inventory: InventorySummaryDTO
    items: List[QueueItemDTO] = Field(default_factory=list)


class UpdateArticleStateRequest(BaseModel):
    state: ReadingStateEnum
    progress: Optional[float] = Field(None, ge=0.0, le=1.0)
    reading_duration_seconds: Optional[int] = Field(None, ge=0)
    is_saved: Optional[bool] = None

