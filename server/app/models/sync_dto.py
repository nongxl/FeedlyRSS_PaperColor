"""Data Transfer Objects for Device Sync Protocol (Phase 6)."""

from __future__ import annotations

from datetime import datetime
from typing import Any, Dict, List, Literal, Optional
from pydantic import BaseModel, Field
from app.models.queue_dto import ReadingStateEnum


class DevicePairRequest(BaseModel):
    device_uid: str
    name: Optional[str] = "PaperColor Device"
    pairing_code: Optional[str] = None
    initial_token: Optional[str] = None


class DevicePairResponse(BaseModel):
    device_id: int
    device_uid: str
    device_token: str
    name: str
    pairing_status: Literal["paired", "already_paired", "code_claimed"]


class DeviceRevokeRequest(BaseModel):
    device_id: Optional[int] = None
    device_uid: Optional[str] = None


class BootstrapResponse(BaseModel):
    server_version: str
    api_version: str
    server_time: str
    session_token: str
    latest_manifest_version: str
    has_incremental_update: bool
    device: Dict[str, Any]
    queue_summary: Dict[str, Any]
    configuration: Dict[str, Any]


class SyncAssetItem(BaseModel):
    asset_id: int
    asset_type: str
    sha256: str
    byte_size: int
    width: int
    height: int


class SyncManifestItem(BaseModel):
    article_id: int
    title: str
    feed_title: str
    content_version: str
    estimated_reading_minutes: int
    priority: int
    queue_type: str
    published_at: str
    assets: List[SyncAssetItem] = Field(default_factory=list)


class IncrementalManifestResponse(BaseModel):
    session_token: str
    manifest_version: str
    is_incremental: bool
    total_active_articles: int
    download_items: List[SyncManifestItem]
    purge_article_ids: List[int]


class SyncStateItem(BaseModel):
    article_id: int
    state: ReadingStateEnum
    progress: float = Field(0.0, ge=0.0, le=1.0)
    reading_duration_seconds: int = Field(0, ge=0)
    is_saved: bool = False
    last_read_at: Optional[str] = None


class BatchStateSyncRequest(BaseModel):
    session_token: Optional[str] = None
    states: List[SyncStateItem] = Field(default_factory=list)


class BatchStateSyncResponse(BaseModel):
    committed_count: int
    failed_count: int
    conflicts_resolved: int


class SyncCompleteRequest(BaseModel):
    session_token: str
    downloaded_count: int = 0
    committed_manifest_version: str


class SyncNowResponse(BaseModel):
    status: Literal["completed", "failed"]
    new_articles_fetched: int
    articles_extracted: int
    latest_manifest_version: str
    total_queue_minutes: int

