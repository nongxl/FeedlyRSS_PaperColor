"""Article Business Logic, Processing, and Normalization Service."""

from __future__ import annotations

import asyncio
import hashlib
import logging
from datetime import datetime, timezone
from typing import TYPE_CHECKING, Any, Dict, List, Optional
from sqlalchemy import select
from sqlalchemy.ext.asyncio import AsyncSession, async_sessionmaker

from app.core.exceptions import ResourceNotFoundException
from app.models.article_blocks import NormalizedArticleDTO
from app.models.entities import Article, Feed, ReadingQueue
from app.services.article_cleaner import html_to_blocks, text_to_blocks
from app.services.article_extractor import ArticleExtractor
from app.services.reading_calculator import calculate_article_stats
from app.storage.article_storage import ArticleStorage
from app.utils.zh_convert import normalize_article_to_simplified

if TYPE_CHECKING:
    from app.services.media_service import MediaService

logger = logging.getLogger("paperfeed.article_service")


class ArticleService:
    """Coordinates article content extraction, normalization, and persistence."""

    def __init__(
        self,
        extractor: ArticleExtractor,
        storage: ArticleStorage,
        media_service: Optional[MediaService] = None,
    ):
        self.extractor = extractor
        self.storage = storage
        self.media_service = media_service

    async def get_article(
        self,
        session: AsyncSession,
        article_id: int,
    ) -> NormalizedArticleDTO:
        """Retrieve normalized article from disk (or process if missing) and convert to Simplified Chinese."""
        cached = self.storage.read_article_json(article_id)
        if cached:
            return normalize_article_to_simplified(cached)

        # Fallback to processing from database record
        dto = await self.process_article(session, article_id)
        if self.media_service:
            try:
                dto = await self.media_service.process_article_media(session, article_id)
            except Exception as me:
                logger.warning("Media preprocessing failed for article %s during get_article: %s", article_id, me)
        return normalize_article_to_simplified(dto)

    async def process_article(
        self,
        session: AsyncSession,
        article_id: int,
        force: bool = False,
    ) -> NormalizedArticleDTO:
        """Extract full-text, convert to structured blocks, and save JSON document."""
        stmt = select(Article, Feed).join(Feed, Article.feed_id == Feed.id).where(Article.id == article_id)
        result = await session.execute(stmt)
        row = result.first()
        if not row:
            raise ResourceNotFoundException(f"Article {article_id} not found.")

        article, feed = row

        # Check if already processed and not forcing re-extraction
        if not force and article.status == "processed":
            existing = self.storage.read_article_json(article_id)
            if existing:
                return existing

        # Execute extraction pipeline
        extraction = await self.extractor.extract(
            url=article.original_url,
            rss_full_html=None,  # Passed in if available
            rss_summary=article.summary,
            proxy_policy=feed.proxy_policy,
            custom_proxy_url=feed.custom_proxy_url,
        )

        blocks = []
        if extraction.html_content:
            blocks = html_to_blocks(extraction.html_content)

        # Fallback to plain text blocks from summary if blocks are empty
        if not blocks and article.summary:
            blocks = text_to_blocks(article.summary)

        # Calculate word count & reading minutes
        word_count, reading_mins = calculate_article_stats(blocks)

        # Formulate deterministic checksum
        raw_payload = f"{article.title}|{word_count}|{len(blocks)}".encode("utf-8")
        checksum = hashlib.sha256(raw_payload).hexdigest()

        # Build normalized DTO (preserve accurate RSS article title)
        final_title = (
            article.title
            if article.title and article.title != "Untitled Article"
            else (extraction.title or article.title)
        )

        dto = NormalizedArticleDTO(
            id=article.id,
            feed_id=article.feed_id,
            title=final_title,
            subtitle=None,
            author=extraction.author or article.author,
            published_at=article.published_at,
            updated_at=datetime.now(timezone.utc),
            canonical_url=article.original_url,
            source_name=feed.title,
            categories=[feed.category] if feed.category else [],
            summary=article.summary,
            content_status=extraction.content_status,  # type: ignore
            content_blocks=blocks,
            word_count=word_count,
            estimated_reading_minutes=reading_mins,
            checksum=checksum,
        )

        # Persist JSON to disk
        file_path = self.storage.write_article_json(dto)

        # Synchronize metadata into SQLite
        await self.storage.sync_to_database(session, article, dto, file_path)

        return dto

    async def batch_process_pending(
        self,
        session_factory: async_sessionmaker[AsyncSession],
        limit: int = 20,
        max_concurrent: Optional[int] = None,
    ) -> Dict[str, Any]:
        """Batch process pending articles concurrently."""
        async with session_factory() as session:
            # Prioritize pending articles that are already in the active reading queue
            queued_stmt = (
                select(Article.id)
                .join(ReadingQueue, ReadingQueue.article_id == Article.id)
                .where(
                    Article.status == "pending",
                    ReadingQueue.sync_status != "removed",
                )
                .order_by(ReadingQueue.priority.desc(), Article.published_at.desc())
                .limit(limit)
            )
            article_ids = list((await session.execute(queued_stmt)).scalars().all())
            seen_ids = set(article_ids)

            if len(article_ids) < limit:
                remaining = limit - len(article_ids)
                fallback_stmt = (
                    select(Article.id)
                    .where(Article.status == "pending")
                    .order_by(Article.published_at.desc())
                    .limit(remaining + len(seen_ids))
                )
                for aid in (await session.execute(fallback_stmt)).scalars().all():
                    if aid not in seen_ids:
                        article_ids.append(aid)
                        seen_ids.add(aid)
                        if len(article_ids) >= limit:
                            break

        if not article_ids:
            return {
                "total_candidates": 0,
                "processed": 0,
                "failed": 0,
            }

        concurrency = max_concurrent or getattr(
            getattr(self.extractor.config, "article_engine", None),
            "max_concurrent_articles",
            6,
        )
        semaphore = asyncio.Semaphore(max(1, concurrency))

        async def _worker(aid: int) -> bool:
            async with semaphore:
                try:
                    async with session_factory() as session:
                        await self.process_article(session, aid)
                        if self.media_service:
                            try:
                                await self.media_service.process_article_media(session, aid)
                            except Exception as me:
                                logger.warning("Media preprocessing failed for article %s: %s", aid, me)
                        return True
                except Exception as e:
                    logger.error("Failed processing article %s: %s", aid, e)
                    return False

        results = await asyncio.gather(*[_worker(aid) for aid in article_ids])
        processed_count = sum(1 for ok in results if ok)
        failed_count = len(results) - processed_count

        return {
            "total_candidates": len(article_ids),
            "processed": processed_count,
            "failed": failed_count,
        }
