"""PaperFeed Server Main Application Entrypoint."""

from __future__ import annotations

from contextlib import asynccontextmanager
from datetime import datetime, timezone
from typing import Optional
from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import RedirectResponse
from sqlalchemy import select

from app.adapters.fetcher import FeedFetcher
from app.core.config import AppConfig, load_config
from app.core.database import DatabaseManager
from app.core.logger import setup_logger
from app.models.entities import ShortLink
from app.services.article_extractor import ArticleExtractor
from app.services.article_service import ArticleService
from app.services.cleanup_service import CleanupService
from app.services.media_service import MediaService
from app.services.queue_scheduler import QueueScheduler
from app.services.queue_service import QueueService
from app.services.sync_service import SyncService
from app.storage.article_storage import ArticleStorage
from app.storage.paths import StorageManager
from app.workers.scheduler import FeedScheduler
from app.api.middleware import register_error_handlers
from app.api.v1.router import api_v1_router
from app.api.admin import router as admin_router


def create_app(
    config: Optional[AppConfig] = None,
    enable_scheduler: bool = True,
) -> FastAPI:
    """Application factory for PaperFeed Server."""
    if config is None:
        config = load_config()

    logger = setup_logger(config)
    db_manager = DatabaseManager(config)
    storage_manager = StorageManager(config)
    fetcher = FeedFetcher(config)
    article_extractor = ArticleExtractor(config)
    article_storage = ArticleStorage(config)
    media_service = MediaService(config, article_storage)
    article_service = ArticleService(
        extractor=article_extractor,
        storage=article_storage,
        media_service=media_service,
    )

    cleanup_service = CleanupService(config)

    queue_scheduler = QueueScheduler(config)
    queue_service = QueueService(config, queue_scheduler)
    sync_service = SyncService(
        config,
        queue_service,
        media_service=media_service,
        session_factory=db_manager.session_factory,
        article_service=article_service,
    )

    scheduler = FeedScheduler(
        config=config,
        session_factory=db_manager.session_factory,
        fetcher=fetcher,
        article_service=article_service,
        cleanup_service=cleanup_service,
        sync_service=sync_service,
    )

    @asynccontextmanager
    async def lifespan(app: FastAPI):
        # Startup
        logger.info(
            "Starting PaperFeed Server [%s mode] on %s:%s...",
            config.server.environment,
            config.server.host,
            config.server.port,
        )
        storage_manager.init_directories()
        await db_manager.init_db()

        # Attach dependencies to app.state
        app.state.config = config
        app.state.logger = logger
        app.state.db_manager = db_manager
        app.state.storage_manager = storage_manager
        app.state.fetcher = fetcher
        app.state.scheduler = scheduler
        app.state.article_extractor = article_extractor
        app.state.article_storage = article_storage
        app.state.article_service = article_service
        app.state.queue_scheduler = queue_scheduler
        app.state.queue_service = queue_service
        app.state.media_service = media_service
        app.state.cleanup_service = cleanup_service
        app.state.sync_service = sync_service

        if enable_scheduler and config.server.environment != "test":
            scheduler.start(auto_schedule=True)

        yield

        # Shutdown
        logger.info("Shutting down PaperFeed Server...")
        if enable_scheduler:
            scheduler.shutdown()
        await db_manager.close()

    app = FastAPI(
        title="PaperFeed Server",
        description="Self-hosted Digital Magazine System for M5Stack PaperColor",
        version="1.0.0",
        lifespan=lifespan,
    )

    register_error_handlers(app)
    app.include_router(api_v1_router)
    app.include_router(admin_router)

    @app.get("/s/{short_code}", tags=["Short Link Redirect"])
    async def redirect_short_link(short_code: str, request: Request):
        """Redirect short code to original article URL."""
        db_mgr = request.app.state.db_manager
        async with db_mgr.session_factory() as session:
            stmt = select(ShortLink).where(ShortLink.short_code == short_code)
            link = (await session.execute(stmt)).scalar_one_or_none()
            if not link:
                raise HTTPException(status_code=404, detail="Short link expired or not found")

            link.click_count += 1
            link.last_accessed_at = datetime.now(timezone.utc)
            await session.commit()
            return RedirectResponse(url=link.original_url, status_code=302)

    @app.get("/", tags=["Root"])
    async def root(request: Request):
        accept = request.headers.get("accept", "")
        if "text/html" in accept:
            return RedirectResponse(url="/admin", status_code=302)
        return {
            "name": "PaperFeed Server",
            "version": "1.0.0",
            "status": "online",
            "admin_ui": "/admin",
            "docs_url": "/docs",
            "health_check": "/api/v1/health",
        }

    return app


# Default ASGI app instance
app = create_app()
