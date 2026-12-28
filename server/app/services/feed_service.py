"""Feed Management and Aggregation Service."""

from __future__ import annotations

import asyncio
import hashlib
import logging
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional
from sqlalchemy import select, delete, update
from sqlalchemy.ext.asyncio import AsyncSession, async_sessionmaker

from app.adapters.fetcher import FeedFetcher
from app.adapters.opml import OpmlImportResult, export_opml
from app.adapters.parser import parse_feed_content
from app.adapters.telegram import is_telegram_channel_url, parse_telegram_channel_html
from app.core.exceptions import ResourceNotFoundException
from app.models.entities import Feed, Article

logger = logging.getLogger("paperfeed.feed_service")


class FeedService:
    """Service handling feed CRUD, OPML import/export, and refresh workflows."""

    @staticmethod
    async def get_feed(session: AsyncSession, feed_id: int) -> Feed:
        """Fetch a single feed or raise ResourceNotFoundException."""
        feed = await session.get(Feed, feed_id)
        if not feed:
            raise ResourceNotFoundException(f"Feed with ID {feed_id} not found.")
        return feed

    @staticmethod
    async def list_feeds(
        session: AsyncSession,
        category: Optional[str] = None,
        is_active: Optional[bool] = None,
    ) -> List[Feed]:
        """List feeds filtered optionally by category or active status."""
        stmt = select(Feed)
        if category:
            stmt = stmt.where(Feed.category == category)
        if is_active is not None:
            stmt = stmt.where(Feed.is_active == is_active)
        stmt = stmt.order_by(Feed.category.asc(), Feed.title.asc())
        result = await session.execute(stmt)
        return list(result.scalars().all())

    @staticmethod
    async def create_feed(
        session: AsyncSession,
        url: str,
        title: str,
        site_url: Optional[str] = None,
        description: Optional[str] = None,
        category: Optional[str] = None,
        proxy_policy: str = "default",
        custom_proxy_url: Optional[str] = None,
        is_active: bool = True,
    ) -> Feed:
        """Create a new feed."""
        existing = await session.execute(select(Feed).where(Feed.url == url))
        if existing.scalar_one_or_none():
            raise ValueError(f"Feed with URL '{url}' already exists.")

        feed = Feed(
            url=url,
            title=title,
            site_url=site_url,
            description=description,
            category=category,
            proxy_policy=proxy_policy,
            custom_proxy_url=custom_proxy_url,
            is_active=is_active,
        )
        session.add(feed)
        await session.commit()
        await session.refresh(feed)
        return feed

    @staticmethod
    async def update_feed(
        session: AsyncSession,
        feed_id: int,
        title: Optional[str] = None,
        category: Optional[str] = None,
        is_active: Optional[bool] = None,
        proxy_policy: Optional[str] = None,
        custom_proxy_url: Optional[str] = None,
    ) -> Feed:
        """Update feed attributes."""
        feed = await FeedService.get_feed(session, feed_id)
        if title is not None:
            feed.title = title
        if category is not None:
            feed.category = category
        if is_active is not None:
            feed.is_active = is_active
        if proxy_policy is not None:
            feed.proxy_policy = proxy_policy
        if custom_proxy_url is not None:
            feed.custom_proxy_url = custom_proxy_url

        await session.commit()
        await session.refresh(feed)
        return feed

    @staticmethod
    async def delete_feed(
        session: AsyncSession,
        feed_id: int,
        cleanup_service: Optional[Any] = None,
    ) -> None:
        """Delete a feed, clean up its disk files if cleanup_service provided, and cascade DB rows."""
        feed = await FeedService.get_feed(session, feed_id)
        if cleanup_service is not None:
            await cleanup_service.cleanup_feed_files(session, feed_id)
        await session.delete(feed)
        await session.commit()

    @staticmethod
    async def import_opml(
        session: AsyncSession,
        opml_result: OpmlImportResult,
    ) -> Dict[str, Any]:
        """Bulk import feed items from OPML with deduplication against existing URLs."""
        imported_count = 0
        skipped_count = 0
        errors: List[str] = list(opml_result.errors)

        # Pre-fetch all existing feed URLs
        existing_urls_result = await session.execute(select(Feed.url))
        existing_urls = set(existing_urls_result.scalars().all())

        for item in opml_result.items:
            if item.xml_url in existing_urls:
                skipped_count += 1
                continue

            try:
                feed = Feed(
                    url=item.xml_url,
                    title=item.title,
                    site_url=item.html_url,
                    description=item.description,
                    category=item.category,
                    proxy_policy="default",
                    is_active=True,
                )
                session.add(feed)
                existing_urls.add(item.xml_url)
                imported_count += 1
            except Exception as e:
                errors.append(f"Failed to stage feed {item.xml_url}: {e}")

        await session.commit()
        return {
            "total_found": opml_result.total_found,
            "imported": imported_count,
            "skipped": skipped_count,
            "errors": errors,
        }

    @staticmethod
    async def export_opml_string(session: AsyncSession) -> str:
        """Export all feeds to OPML 2.0 XML string."""
        feeds = await FeedService.list_feeds(session)
        return export_opml(feeds)

    @staticmethod
    async def refresh_feed(
        session: AsyncSession,
        feed_id: int,
        fetcher: FeedFetcher,
        **kwargs: Any,
    ) -> Dict[str, Any]:
        """Alias for refresh_single_feed to maintain interface compatibility."""
        return await FeedService.refresh_single_feed(session, feed_id, fetcher)

    @staticmethod
    async def refresh_single_feed(
        session: AsyncSession,
        feed_id: int,
        fetcher: FeedFetcher,
    ) -> Dict[str, Any]:
        """Fetch remote feed, parse items, and insert new articles idempotently."""
        feed = await FeedService.get_feed(session, feed_id)

        response = await fetcher.fetch(
            url=feed.url,
            proxy_policy=feed.proxy_policy,
            custom_proxy_url=feed.custom_proxy_url,
            etag=feed.etag,
            last_modified=feed.last_modified,
        )

        now = datetime.now(timezone.utc)
        feed.last_fetched_at = now

        if response.error_message:
            feed.failure_count += 1
            feed.last_error = response.error_message
            if feed.failure_count >= 3:
                feed.fetch_status = "error"
            await session.commit()
            return {
                "feed_id": feed_id,
                "status": "error",
                "new_articles": 0,
                "error": response.error_message,
            }

        # 304 Not Modified
        if not response.is_modified:
            feed.failure_count = 0
            feed.last_error = None
            feed.fetch_status = "ok"
            await session.commit()
            return {
                "feed_id": feed_id,
                "status": "not_modified",
                "new_articles": 0,
            }

        # Process received feed content
        try:
            if is_telegram_channel_url(feed.url):
                parsed = parse_telegram_channel_html(response.content or "", feed.url)
            else:
                parsed = parse_feed_content(response.content or "")
            if parsed.title and feed.title in ("Untitled Feed", feed.url):
                feed.title = parsed.title
            if parsed.site_url and not feed.site_url:
                feed.site_url = parsed.site_url
            if parsed.description and not feed.description:
                feed.description = parsed.description

            feed.etag = response.etag
            feed.last_modified = response.last_modified
            feed.fetch_status = "ok"
            feed.failure_count = 0
            feed.last_error = None

            # Deduplicate articles by GUID
            existing_guids_stmt = select(Article.guid).where(Article.feed_id == feed.id)
            existing_guids_res = await session.execute(existing_guids_stmt)
            existing_guids = set(existing_guids_res.scalars().all())

            new_articles_count = 0
            for entry in parsed.entries:
                if entry.guid in existing_guids:
                    continue

                content_hash = hashlib.sha256(
                    (entry.title + (entry.summary or "")).encode("utf-8")
                ).hexdigest()

                article = Article(
                    feed_id=feed.id,
                    guid=entry.guid,
                    original_url=entry.original_url,
                    title=entry.title,
                    author=entry.author,
                    summary=entry.summary,
                    published_at=entry.published_at,
                    content_hash=content_hash,
                    status="pending",
                )
                session.add(article)
                existing_guids.add(entry.guid)
                new_articles_count += 1

            await session.commit()
            return {
                "feed_id": feed_id,
                "status": "updated",
                "new_articles": new_articles_count,
            }

        except Exception as e:
            logger.error("Failed to parse and store feed %s: %s", feed.url, e, exc_info=True)
            feed.failure_count += 1
            feed.last_error = f"Parse Error: {str(e)}"
            await session.commit()
            return {
                "feed_id": feed_id,
                "status": "error",
                "new_articles": 0,
                "error": str(e),
            }

    @staticmethod
    async def refresh_all_active_feeds(
        session_factory: async_sessionmaker[AsyncSession],
        fetcher: FeedFetcher,
        max_concurrent: int = 5,
    ) -> Dict[str, Any]:
        """Concurrently refresh all active feeds with controlled concurrency."""
        async with session_factory() as session:
            stmt = select(Feed.id).where(Feed.is_active == True)  # noqa: E712
            feed_ids = list((await session.execute(stmt)).scalars().all())

        semaphore = asyncio.Semaphore(max_concurrent)

        async def _worker(feed_id: int):
            async with semaphore:
                async with session_factory() as session:
                    return await FeedService.refresh_single_feed(session, feed_id, fetcher)

        results = await asyncio.gather(*[_worker(fid) for fid in feed_ids], return_exceptions=True)

        total_new = 0
        successful = 0
        failed = 0

        for res in results:
            if isinstance(res, dict):
                if res.get("status") in ("updated", "not_modified"):
                    successful += 1
                    total_new += res.get("new_articles", 0)
                else:
                    failed += 1
            else:
                failed += 1

        return {
            "total_feeds": len(feed_ids),
            "successful_feeds": successful,
            "failed_feeds": failed,
            "total_new_articles": total_new,
        }

