"""Storage Cleanup Service for Expired Articles, Media Assets, and Orphan Files."""

from __future__ import annotations

import logging
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any, Dict, List, Set

from sqlalchemy import delete, select
from sqlalchemy.ext.asyncio import AsyncSession, async_sessionmaker

from app.core.config import AppConfig
from app.models.entities import Article, ArticleContent, Asset, ReadingQueue, ReadingState

logger = logging.getLogger("paperfeed.cleanup")


class CleanupService:
    """Handles safe expiration cleanup of old articles, dithered media, and orphan files."""

    def __init__(self, config: AppConfig):
        self.config = config
        self.articles_dir = Path(config.storage.articles_dir)
        self.media_dir = Path(config.storage.media_dir)

    def _is_within_dir(self, file_path: Path, parent_dir: Path) -> bool:
        try:
            file_path.resolve().relative_to(parent_dir.resolve())
            return True
        except ValueError:
            return False

    def _resolve_media_path(self, local_path: str) -> Path:
        p = Path(local_path)
        if p.is_absolute():
            return p
        # Check relative to CWD first; fallback to media_dir / filename
        if p.exists():
            return p
        return self.media_dir / p.name

    def _delete_file_safe(self, file_path: Path) -> int:
        """Delete a file if it exists and return reclaimed byte size."""
        try:
            if file_path.is_file():
                size = file_path.stat().st_size
                file_path.unlink()
                return size
        except Exception as e:
            logger.warning("Failed to delete file %s: %s", file_path, e)
        return 0

    async def _delete_unreferenced_media(
        self,
        session: AsyncSession,
        candidate_paths: Set[str],
    ) -> tuple[int, int]:
        """Delete disk media files only when no Asset rows still reference them."""
        deleted_count = 0
        reclaimed_bytes = 0
        if not candidate_paths:
            return 0, 0

        # Query remaining references for candidate paths
        stmt = select(Asset.local_path).where(Asset.local_path.in_(candidate_paths))
        still_referenced = set((await session.execute(stmt)).scalars().all())

        # Also check by filename in case relative/absolute forms differ
        still_referenced_names = {Path(p).name for p in still_referenced}

        for raw_path in candidate_paths:
            if raw_path in still_referenced or Path(raw_path).name in still_referenced_names:
                continue
            resolved = self._resolve_media_path(raw_path)
            if self._is_within_dir(resolved, self.media_dir):
                reclaimed = self._delete_file_safe(resolved)
                if reclaimed > 0 or not resolved.exists():
                    if reclaimed > 0:
                        deleted_count += 1
                        reclaimed_bytes += reclaimed

        return deleted_count, reclaimed_bytes

    async def cleanup_expired_articles(
        self,
        session: AsyncSession,
        retention_days: int | None = None,
    ) -> Dict[str, Any]:
        """Prune disk JSON and unreferenced media for expired articles while keeping GUIDs."""
        if not self.config.storage.cleanup_enabled:
            return {
                "skipped": True,
                "articles_purged": 0,
                "json_files_deleted": 0,
                "media_files_deleted": 0,
                "reclaimed_bytes": 0,
            }

        days = retention_days if retention_days is not None else self.config.storage.article_retention_days
        if days <= 0:
            return {
                "skipped": True,
                "articles_purged": 0,
                "json_files_deleted": 0,
                "media_files_deleted": 0,
                "reclaimed_bytes": 0,
            }

        cutoff = datetime.now(timezone.utc) - timedelta(days=days)

        # Protect starred articles and articles still in active reading queues
        starred_stmt = select(ReadingState.article_id).where(ReadingState.is_starred == True)  # noqa: E712
        queued_stmt = select(ReadingQueue.article_id).where(ReadingQueue.sync_status != "removed")
        protected_ids: Set[int] = set((await session.execute(starred_stmt)).scalars().all())
        protected_ids.update((await session.execute(queued_stmt)).scalars().all())

        stmt = select(Article).where(
            Article.published_at < cutoff,
            Article.status != "purged",
        )
        if protected_ids:
            stmt = stmt.where(Article.id.notin_(protected_ids))

        expired_articles: List[Article] = list((await session.execute(stmt)).scalars().all())
        if not expired_articles:
            return {
                "skipped": False,
                "articles_purged": 0,
                "json_files_deleted": 0,
                "media_files_deleted": 0,
                "reclaimed_bytes": 0,
            }

        expired_ids = [a.id for a in expired_articles]

        # Collect candidate media paths before deleting Asset rows
        asset_stmt = select(Asset.local_path).where(Asset.article_id.in_(expired_ids))
        candidate_media_paths: Set[str] = set((await session.execute(asset_stmt)).scalars().all())

        # Remove ArticleContent and Asset DB rows
        await session.execute(delete(ArticleContent).where(ArticleContent.article_id.in_(expired_ids)))
        await session.execute(delete(Asset).where(Asset.article_id.in_(expired_ids)))

        # Mark articles as purged while preserving GUID so feeds do not re-ingest them
        json_deleted = 0
        reclaimed_bytes = 0
        for article in expired_articles:
            article.status = "purged"
            article.summary = None

            json_path = self.articles_dir / f"{article.id}.json"
            if json_path.is_file():
                reclaimed = self._delete_file_safe(json_path)
                reclaimed_bytes += reclaimed
                json_deleted += 1
            tmp_path = json_path.with_suffix(".tmp")
            if tmp_path.is_file():
                reclaimed_bytes += self._delete_file_safe(tmp_path)

        await session.commit()

        media_deleted, media_reclaimed = await self._delete_unreferenced_media(session, candidate_media_paths)
        reclaimed_bytes += media_reclaimed

        result = {
            "skipped": False,
            "articles_purged": len(expired_ids),
            "json_files_deleted": json_deleted,
            "media_files_deleted": media_deleted,
            "reclaimed_bytes": reclaimed_bytes,
        }
        logger.info("Expired article cleanup finished: %s", result)
        return result

    async def cleanup_feed_files(
        self,
        session: AsyncSession,
        feed_id: int,
    ) -> Dict[str, int]:
        """Remove disk JSON and unreferenced media files for a feed before deleting it."""
        art_stmt = select(Article.id).where(Article.feed_id == feed_id)
        article_ids = list((await session.execute(art_stmt)).scalars().all())
        if not article_ids:
            return {"json_files_deleted": 0, "media_files_deleted": 0, "reclaimed_bytes": 0}

        asset_stmt = select(Asset.local_path).where(Asset.article_id.in_(article_ids))
        candidate_media_paths: Set[str] = set((await session.execute(asset_stmt)).scalars().all())

        # Exclude assets belonging to this feed when checking remaining references
        other_stmt = select(Asset.local_path).where(
            Asset.local_path.in_(candidate_media_paths),
            Asset.article_id.notin_(article_ids),
        ) if candidate_media_paths else None
        still_used = set((await session.execute(other_stmt)).scalars().all()) if other_stmt is not None else set()
        still_used_names = {Path(p).name for p in still_used}

        json_deleted = 0
        reclaimed_bytes = 0
        for aid in article_ids:
            json_path = self.articles_dir / f"{aid}.json"
            if json_path.is_file():
                reclaimed_bytes += self._delete_file_safe(json_path)
                json_deleted += 1

        media_deleted = 0
        for raw_path in candidate_media_paths:
            if raw_path in still_used or Path(raw_path).name in still_used_names:
                continue
            resolved = self._resolve_media_path(raw_path)
            if self._is_within_dir(resolved, self.media_dir):
                reclaimed = self._delete_file_safe(resolved)
                if reclaimed > 0:
                    media_deleted += 1
                    reclaimed_bytes += reclaimed

        return {
            "json_files_deleted": json_deleted,
            "media_files_deleted": media_deleted,
            "reclaimed_bytes": reclaimed_bytes,
        }

    async def cleanup_orphan_files(self, session: AsyncSession) -> Dict[str, int]:
        """Delete orphan JSON and media files on disk that have no active DB references."""
        json_deleted = 0
        media_deleted = 0
        reclaimed_bytes = 0

        if self.articles_dir.is_dir():
            active_ids_stmt = select(Article.id).where(Article.status != "purged")
            active_ids = set((await session.execute(active_ids_stmt)).scalars().all())
            for json_file in self.articles_dir.glob("*.json"):
                try:
                    aid = int(json_file.stem)
                except ValueError:
                    continue
                if aid not in active_ids:
                    reclaimed = self._delete_file_safe(json_file)
                    if reclaimed > 0:
                        json_deleted += 1
                        reclaimed_bytes += reclaimed

        if self.media_dir.is_dir():
            asset_paths_stmt = select(Asset.local_path)
            referenced_names = {Path(p).name for p in (await session.execute(asset_paths_stmt)).scalars().all()}
            for media_file in self.media_dir.iterdir():
                if not media_file.is_file():
                    continue
                if media_file.name not in referenced_names:
                    reclaimed = self._delete_file_safe(media_file)
                    if reclaimed > 0:
                        media_deleted += 1
                        reclaimed_bytes += reclaimed

        return {
            "orphan_json_deleted": json_deleted,
            "orphan_media_deleted": media_deleted,
            "reclaimed_bytes": reclaimed_bytes,
        }

    async def run_full_cleanup(
        self,
        session_factory: async_sessionmaker[AsyncSession],
        retention_days: int | None = None,
    ) -> Dict[str, Any]:
        """Run both expired article pruning and orphan file cleanup."""
        async with session_factory() as session:
            expired_res = await self.cleanup_expired_articles(session, retention_days=retention_days)
            orphan_res = await self.cleanup_orphan_files(session)

        return {
            "articles_purged": expired_res["articles_purged"],
            "json_files_deleted": expired_res["json_files_deleted"] + orphan_res["orphan_json_deleted"],
            "media_files_deleted": expired_res["media_files_deleted"] + orphan_res["orphan_media_deleted"],
            "reclaimed_bytes": expired_res["reclaimed_bytes"] + orphan_res["reclaimed_bytes"],
        }
