"""SQLAlchemy 2.0 ORM Entity Definitions based on DATABASE.md."""

from __future__ import annotations

from datetime import datetime
from typing import List, Optional
from sqlalchemy import (
    Boolean,
    Float,
    ForeignKey,
    Index,
    Integer,
    String,
    Text,
    UniqueConstraint,
    DateTime,
)
from sqlalchemy.orm import Mapped, mapped_column, relationship
from app.models.base import Base, utc_now


class Feed(Base):
    """RSS / Atom Feed Subscription."""

    __tablename__ = "feeds"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    url: Mapped[str] = mapped_column(String(1024), unique=True, nullable=False, index=True)
    title: Mapped[str] = mapped_column(String(255), nullable=False)
    site_url: Mapped[Optional[str]] = mapped_column(String(1024), nullable=True)
    description: Mapped[Optional[str]] = mapped_column(Text, nullable=True)
    category: Mapped[Optional[str]] = mapped_column(String(128), nullable=True, index=True)
    is_active: Mapped[bool] = mapped_column(Boolean, default=True, nullable=False)
    proxy_policy: Mapped[str] = mapped_column(String(32), default="default", nullable=False)
    custom_proxy_url: Mapped[Optional[str]] = mapped_column(String(512), nullable=True)
    etag: Mapped[Optional[str]] = mapped_column(String(255), nullable=True)
    last_modified: Mapped[Optional[str]] = mapped_column(String(255), nullable=True)
    fetch_status: Mapped[str] = mapped_column(String(32), default="ok", nullable=False)
    failure_count: Mapped[int] = mapped_column(Integer, default=0, nullable=False)
    last_error: Mapped[Optional[str]] = mapped_column(Text, nullable=True)
    last_fetched_at: Mapped[Optional[datetime]] = mapped_column(DateTime(timezone=True), nullable=True)
    refresh_interval_minutes: Mapped[Optional[int]] = mapped_column(Integer, nullable=True)

    articles: Mapped[List[Article]] = relationship(
        "Article", back_populates="feed", cascade="all, delete-orphan"
    )


class Article(Base):
    """Extracted Article Metadata."""

    __tablename__ = "articles"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    feed_id: Mapped[int] = mapped_column(
        Integer, ForeignKey("feeds.id", ondelete="CASCADE"), nullable=False, index=True
    )
    guid: Mapped[str] = mapped_column(String(1024), nullable=False)
    original_url: Mapped[str] = mapped_column(String(2048), nullable=False)
    title: Mapped[str] = mapped_column(String(512), nullable=False)
    author: Mapped[Optional[str]] = mapped_column(String(255), nullable=True)
    summary: Mapped[Optional[str]] = mapped_column(Text, nullable=True)
    published_at: Mapped[datetime] = mapped_column(
        DateTime(timezone=True), default=utc_now, nullable=False, index=True
    )
    word_count: Mapped[int] = mapped_column(Integer, default=0, nullable=False)
    estimated_reading_minutes: Mapped[int] = mapped_column(Integer, default=1, nullable=False)
    content_hash: Mapped[str] = mapped_column(String(64), nullable=False)
    status: Mapped[str] = mapped_column(String(32), default="pending", nullable=False, index=True)

    feed: Mapped[Feed] = relationship("Feed", back_populates="articles")
    content: Mapped[Optional[ArticleContent]] = relationship(
        "ArticleContent", back_populates="article", uselist=False, cascade="all, delete-orphan"
    )
    assets: Mapped[List[Asset]] = relationship(
        "Asset", back_populates="article", cascade="all, delete-orphan"
    )

    __table_args__ = (
        UniqueConstraint("feed_id", "guid", name="uq_feed_guid"),
    )


class ArticleContent(Base):
    """Cleaned Article Storage Path and Digest."""

    __tablename__ = "article_contents"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    article_id: Mapped[int] = mapped_column(
        Integer, ForeignKey("articles.id", ondelete="CASCADE"), unique=True, nullable=False
    )
    file_path: Mapped[str] = mapped_column(String(1024), nullable=False)
    byte_size: Mapped[int] = mapped_column(Integer, nullable=False)
    content_format: Mapped[str] = mapped_column(String(32), default="json_blocks", nullable=False)
    summary: Mapped[Optional[str]] = mapped_column(Text, nullable=True)

    article: Mapped[Article] = relationship("Article", back_populates="content")


class Asset(Base):
    """Spectra 6 Dithered Media Assets."""

    __tablename__ = "assets"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    article_id: Mapped[int] = mapped_column(
        Integer, ForeignKey("articles.id", ondelete="CASCADE"), nullable=False, index=True
    )
    asset_type: Mapped[str] = mapped_column(String(32), nullable=False)  # cover, inline_image, qr_code
    original_url: Mapped[Optional[str]] = mapped_column(String(2048), nullable=True)
    local_path: Mapped[str] = mapped_column(String(1024), nullable=False)
    mime_type: Mapped[str] = mapped_column(String(64), nullable=False)
    byte_size: Mapped[int] = mapped_column(Integer, nullable=False)
    sha256: Mapped[str] = mapped_column(String(64), nullable=False)
    width: Mapped[int] = mapped_column(Integer, default=400, nullable=False)
    height: Mapped[int] = mapped_column(Integer, default=600, nullable=False)

    article: Mapped[Article] = relationship("Article", back_populates="assets")


class ShortLink(Base):
    """Short URL mapping for QR codes and external jumps."""

    __tablename__ = "short_links"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    short_code: Mapped[str] = mapped_column(String(32), unique=True, nullable=False, index=True)
    original_url: Mapped[str] = mapped_column(String(2048), nullable=False)
    click_count: Mapped[int] = mapped_column(Integer, default=0, nullable=False)
    last_accessed_at: Mapped[Optional[datetime]] = mapped_column(DateTime(timezone=True), nullable=True)


class Device(Base):
    """Registered PaperColor Client Device."""

    __tablename__ = "devices"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    device_uid: Mapped[str] = mapped_column(String(128), unique=True, nullable=False)
    name: Mapped[str] = mapped_column(String(128), nullable=False)
    auth_token: Mapped[str] = mapped_column(String(255), nullable=False)
    pairing_code: Mapped[Optional[str]] = mapped_column(String(32), nullable=True, index=True)
    is_revoked: Mapped[bool] = mapped_column(Boolean, default=False, nullable=False)
    current_manifest_version: Mapped[Optional[str]] = mapped_column(String(64), nullable=True)
    firmware_version: Mapped[Optional[str]] = mapped_column(String(64), nullable=True)
    last_seen_at: Mapped[Optional[datetime]] = mapped_column(DateTime(timezone=True), nullable=True)
    storage_limit_mb: Mapped[int] = mapped_column(Integer, default=2048, nullable=False)

    queue_items: Mapped[List[ReadingQueue]] = relationship(
        "ReadingQueue", back_populates="device", cascade="all, delete-orphan"
    )
    reading_states: Mapped[List[ReadingState]] = relationship(
        "ReadingState", back_populates="device", cascade="all, delete-orphan"
    )
    sync_sessions: Mapped[List[SyncSession]] = relationship(
        "SyncSession", back_populates="device", cascade="all, delete-orphan"
    )


class ReadingQueue(Base):
    """Curated Reading Queue Assignment."""

    __tablename__ = "reading_queue"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    device_id: Mapped[int] = mapped_column(
        Integer, ForeignKey("devices.id", ondelete="CASCADE"), nullable=False
    )
    article_id: Mapped[int] = mapped_column(
        Integer, ForeignKey("articles.id", ondelete="CASCADE"), nullable=False
    )
    queue_type: Mapped[str] = mapped_column(String(32), default="fresh", nullable=False)  # fresh, backlog
    priority: Mapped[int] = mapped_column(Integer, default=0, nullable=False)
    sync_status: Mapped[str] = mapped_column(String(32), default="queued", nullable=False)  # queued, synced, removed
    queued_at: Mapped[datetime] = mapped_column(DateTime(timezone=True), default=utc_now, nullable=False)
    delivered_at: Mapped[Optional[datetime]] = mapped_column(DateTime(timezone=True), nullable=True)

    device: Mapped[Device] = relationship("Device", back_populates="queue_items")
    article: Mapped[Article] = relationship("Article")

    __table_args__ = (
        UniqueConstraint("device_id", "article_id", name="uq_device_article_queue"),
        Index("idx_reading_queue_sync", "device_id", "sync_status"),
    )


class ReadingState(Base):
    """Reading Progress and Star State."""

    __tablename__ = "reading_states"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    device_id: Mapped[int] = mapped_column(
        Integer, ForeignKey("devices.id", ondelete="CASCADE"), nullable=False
    )
    article_id: Mapped[int] = mapped_column(
        Integer, ForeignKey("articles.id", ondelete="CASCADE"), nullable=False
    )
    state: Mapped[str] = mapped_column(String(32), default="unread", nullable=False)  # unread, reading, read, archived
    progress: Mapped[float] = mapped_column(Float, default=0.0, nullable=False)
    reading_duration_seconds: Mapped[int] = mapped_column(Integer, default=0, nullable=False)
    is_starred: Mapped[bool] = mapped_column(Boolean, default=False, nullable=False)
    last_read_at: Mapped[Optional[datetime]] = mapped_column(DateTime(timezone=True), nullable=True)
    synced_at: Mapped[datetime] = mapped_column(DateTime(timezone=True), default=utc_now, nullable=False)

    device: Mapped[Device] = relationship("Device", back_populates="reading_states")
    article: Mapped[Article] = relationship("Article")

    __table_args__ = (
        UniqueConstraint("device_id", "article_id", name="uq_device_article_state"),
    )


class SyncSession(Base):
    """Audit Log for Incremental Synchronization Sessions."""

    __tablename__ = "sync_sessions"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    device_id: Mapped[int] = mapped_column(
        Integer, ForeignKey("devices.id", ondelete="CASCADE"), nullable=False
    )
    session_token: Mapped[str] = mapped_column(String(64), unique=True, nullable=False)
    client_version: Mapped[Optional[str]] = mapped_column(String(64), nullable=True)
    status: Mapped[str] = mapped_column(String(32), default="active", nullable=False)  # active, completed, failed
    items_downloaded: Mapped[int] = mapped_column(Integer, default=0, nullable=False)
    items_uploaded: Mapped[int] = mapped_column(Integer, default=0, nullable=False)
    started_at: Mapped[datetime] = mapped_column(DateTime(timezone=True), default=utc_now, nullable=False)
    completed_at: Mapped[Optional[datetime]] = mapped_column(DateTime(timezone=True), nullable=True)

    device: Mapped[Device] = relationship("Device", back_populates="sync_sessions")

