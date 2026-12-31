"""Background Feed Polling Scheduler using APScheduler."""

from __future__ import annotations

import logging
from typing import Any, Optional
from apscheduler.schedulers.asyncio import AsyncIOScheduler
from sqlalchemy.ext.asyncio import AsyncSession, async_sessionmaker

from app.adapters.fetcher import FeedFetcher
from app.core.config import AppConfig
from app.services.feed_service import FeedService

logger = logging.getLogger("paperfeed.scheduler")


class FeedScheduler:
    """Manages background periodic feed updates."""

    def __init__(
        self,
        config: AppConfig,
        session_factory: async_sessionmaker[AsyncSession],
        fetcher: FeedFetcher,
        article_service: Optional[Any] = None,
        cleanup_service: Optional[Any] = None,
        sync_service: Optional[Any] = None,
    ):
        self.config = config
        self.session_factory = session_factory
        self.fetcher = fetcher
        self.article_service = article_service
        self.cleanup_service = cleanup_service
        self.sync_service = sync_service
        self.scheduler = AsyncIOScheduler()
        self.is_running = False

    async def _scheduled_refresh_job(self):
        """Cron/Interval job running all active feeds."""
        logger.info("Executing scheduled feed refresh job...")
        try:
            result = await FeedService.refresh_all_active_feeds(
                session_factory=self.session_factory,
                fetcher=self.fetcher,
                max_concurrent=self.config.feed_engine.max_concurrent_fetches,
            )
            logger.info("Scheduled feed refresh completed: %s", result)
            if self.article_service:
                extract_res = await self.article_service.batch_process_pending(
                    self.session_factory,
                    limit=30,
                )
                logger.info("Scheduled article & media preprocessing completed: %s", extract_res)
            if self.sync_service:
                queue_media_res = await self.sync_service.prepare_active_queue_media(
                    self.session_factory,
                )
                logger.info("Scheduled active queue media backfill completed: %s", queue_media_res)
        except Exception as e:
            logger.error("Error during scheduled feed refresh: %s", e, exc_info=True)

    async def _scheduled_cleanup_job(self):
        """Periodic job cleaning up expired articles and unreferenced media."""
        if not self.cleanup_service:
            return
        logger.info("Executing scheduled storage cleanup job...")
        try:
            result = await self.cleanup_service.run_full_cleanup(self.session_factory)
            logger.info("Scheduled storage cleanup completed: %s", result)
        except Exception as e:
            logger.error("Error during scheduled storage cleanup: %s", e, exc_info=True)

    def start(self, auto_schedule: bool = True) -> None:
        """Start scheduler and register periodic job."""
        if self.is_running:
            return

        interval_minutes = self.config.feed_engine.refresh_interval_minutes
        if auto_schedule and interval_minutes > 0:
            self.scheduler.add_job(
                self._scheduled_refresh_job,
                "interval",
                minutes=interval_minutes,
                id="feed_refresh_periodic",
                replace_existing=True,
            )
            logger.info(
                "Registered periodic feed refresh job every %s minutes.", interval_minutes
            )

        cleanup_hours = self.config.storage.cleanup_interval_hours
        if (
            auto_schedule
            and self.cleanup_service is not None
            and self.config.storage.cleanup_enabled
            and cleanup_hours > 0
        ):
            self.scheduler.add_job(
                self._scheduled_cleanup_job,
                "interval",
                hours=cleanup_hours,
                id="storage_cleanup_periodic",
                replace_existing=True,
            )
            logger.info(
                "Registered periodic storage cleanup job every %s hours (retention=%s days).",
                cleanup_hours,
                self.config.storage.article_retention_days,
            )

        self.scheduler.start()
        self.is_running = True
        logger.info("Feed scheduler started.")

    def shutdown(self) -> None:
        """Shutdown scheduler cleanly."""
        if self.is_running:
            self.scheduler.shutdown(wait=False)
            self.is_running = False
            logger.info("Feed scheduler shut down.")

