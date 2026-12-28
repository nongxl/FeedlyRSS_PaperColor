"""Comprehensive Unit and Integration Tests for Reading Queue (Phase 4)."""

from datetime import datetime, timedelta, timezone
from pathlib import Path
import pytest
from httpx import ASGITransport, AsyncClient

from app.core.config import AppConfig
from app.models.entities import Article, Device, Feed
from app.models.queue_dto import ContentPoolEnum, ReadingStateEnum, UpdateArticleStateRequest
from app.services.feed_service import FeedService
from app.services.queue_scheduler import QueueScheduler
from app.services.queue_service import QueueService
from app.main import create_app


def test_content_pool_classification():
    """Verify articles are accurately partitioned into Fresh, Backlog, or Archive pools."""
    config = AppConfig()
    config.reading_queue.fresh_window_hours = 48
    config.reading_queue.backlog_window_days = 14
    scheduler = QueueScheduler(config)

    now = datetime(2026, 11, 4, 12, 0, tzinfo=timezone.utc)

    # 1. Published 10 hours ago -> Fresh
    fresh_time = now - timedelta(hours=10)
    assert scheduler.classify_pool(fresh_time, now) == ContentPoolEnum.FRESH

    # 2. Published 5 days ago -> Backlog
    backlog_time = now - timedelta(days=5)
    assert scheduler.classify_pool(backlog_time, now) == ContentPoolEnum.BACKLOG

    # 3. Published 30 days ago -> Archive
    archive_time = now - timedelta(days=30)
    assert scheduler.classify_pool(archive_time, now) == ContentPoolEnum.ARCHIVE


@pytest.mark.asyncio
async def test_queue_curation_budget_and_feed_fairness(tmp_path: Path):
    """Verify queue curate selects up to target minutes and caps articles per feed."""
    db_file = tmp_path / "test_queue_algo.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)
    config.reading_queue.target_inventory_minutes = 60
    config.reading_queue.low_inventory_threshold_minutes = 20
    config.reading_queue.max_articles_per_feed = 2  # Max 2 articles per feed
    config.reading_queue.fresh_ratio = 0.5

    scheduler = QueueScheduler(config)
    queue_service = QueueService(config, scheduler)

    app = create_app(config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        now = datetime.now(timezone.utc)

        async with session_factory() as session:
            # Create two feeds
            feed_a = await FeedService.create_feed(session, "https://a.com/rss", "Feed A")
            feed_b = await FeedService.create_feed(session, "https://b.com/rss", "Feed B")

            # Feed A: 5 fresh articles (each 10 mins)
            for i in range(5):
                art = Article(
                    feed_id=feed_a.id,
                    guid=f"art-a-{i}",
                    original_url=f"https://a.com/posts/{i}",
                    title=f"Article A {i}",
                    published_at=now - timedelta(hours=i + 1),
                    estimated_reading_minutes=10,
                    content_hash=f"hash-a-{i}",
                    status="processed",
                )
                session.add(art)

            # Feed B: 5 backlog articles (each 15 mins)
            for j in range(5):
                art = Article(
                    feed_id=feed_b.id,
                    guid=f"art-b-{j}",
                    original_url=f"https://b.com/posts/{j}",
                    title=f"Article B {j}",
                    published_at=now - timedelta(days=j + 3),
                    estimated_reading_minutes=15,
                    content_hash=f"hash-b-{j}",
                    status="processed",
                )
                session.add(art)

            await session.commit()

            # Curate queue
            manifest = await queue_service.replenish_queue(session, force=True)

            assert len(manifest.items) > 0
            # Feed fairness: Feed A should have at most max_articles_per_feed (2)
            feed_a_items = [it for it in manifest.items if it.feed_title == "Feed A"]
            assert len(feed_a_items) <= 2

            # Total minutes should approach or satisfy target (target=60)
            assert manifest.inventory.total_reading_minutes >= 30
            assert manifest.inventory.fresh_count > 0
            assert manifest.inventory.backlog_count > 0


@pytest.mark.asyncio
async def test_reading_state_decoupling_and_removal(tmp_path: Path):
    """Verify read articles are evicted from active queue while star/saved status is preserved."""
    db_file = tmp_path / "test_state.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)
    config.reading_queue.target_inventory_minutes = 45
    config.reading_queue.low_inventory_threshold_minutes = 15

    app = create_app(config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        queue_service = app.state.queue_service
        now = datetime.now(timezone.utc)

        async with session_factory() as session:
            feed = await FeedService.create_feed(session, "https://example.com/rss", "Sample Feed")
            art1 = Article(
                feed_id=feed.id,
                guid="art-1",
                original_url="https://example.com/1",
                title="Article 1",
                published_at=now - timedelta(hours=2),
                estimated_reading_minutes=15,
                content_hash="h1",
                status="processed",
            )
            art2 = Article(
                feed_id=feed.id,
                guid="art-2",
                original_url="https://example.com/2",
                title="Article 2",
                published_at=now - timedelta(hours=3),
                estimated_reading_minutes=20,
                content_hash="h2",
                status="processed",
            )
            session.add_all([art1, art2])
            await session.commit()
            art1_id = art1.id
            art2_id = art2.id

            # Populate queue
            await queue_service.replenish_queue(session, force=True)

            # 1. Update Article 1 to READ and SAVED
            await queue_service.update_article_reading_state(
                session=session,
                article_id=art1_id,
                req=UpdateArticleStateRequest(
                    state=ReadingStateEnum.READ,
                    progress=1.0,
                    is_saved=True,
                ),
            )

            # Check that saved state is decoupled and retained
            manifest_after_save = await queue_service.get_queue_manifest(session)
            item1 = next((it for it in manifest_after_save.items if it.article_id == art1_id), None)
            assert item1 is not None
            assert item1.is_saved is True
            assert item1.reading_state == "READ"

            # 2. Update Article 2 to READ (without saved) -> evicted from active queue
            await queue_service.update_article_reading_state(
                session=session,
                article_id=art2_id,
                req=UpdateArticleStateRequest(
                    state=ReadingStateEnum.READ,
                    progress=1.0,
                    is_saved=False,
                ),
            )

            manifest_after_read = await queue_service.get_queue_manifest(session)
            item2 = next((it for it in manifest_after_read.items if it.article_id == art2_id), None)
            # Item 2 is dismissed/read without save, so evicted from queue
            assert item2 is None


@pytest.mark.asyncio
async def test_queue_rest_endpoints(tmp_path: Path):
    """Verify REST API queue manifest, inventory check, and state update endpoints."""
    db_file = tmp_path / "test_queue_api.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)
    config.reading_queue.target_inventory_minutes = 60

    app = create_app(config, enable_scheduler=False)

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            session_factory = app.state.db_manager.session_factory
            now = datetime.now(timezone.utc)

            # Seed data
            async with session_factory() as session:
                feed = await FeedService.create_feed(session, "https://api-q.com/rss", "API Queue Feed")
                art = Article(
                    feed_id=feed.id,
                    guid="api-q-1",
                    original_url="https://api-q.com/1",
                    title="API Queue Article",
                    published_at=now - timedelta(hours=1),
                    estimated_reading_minutes=25,
                    content_hash="q-hash",
                    status="processed",
                )
                session.add(art)
                await session.commit()
                art_id = art.id

            # 1. GET /api/v1/queue (auto replenish)
            resp_manifest = await client.get("/api/v1/queue")
            assert resp_manifest.status_code == 200
            data = resp_manifest.json()
            assert "inventory" in data
            assert len(data["items"]) >= 1
            assert data["items"][0]["article_id"] == art_id

            # 2. GET /api/v1/queue/inventory
            resp_inv = await client.get("/api/v1/queue/inventory")
            assert resp_inv.status_code == 200
            inv = resp_inv.json()
            assert inv["total_reading_minutes"] >= 25
            assert inv["target_minutes"] == 60

            # 3. POST /api/v1/queue/items/{id}/state
            resp_state = await client.post(
                f"/api/v1/queue/items/{art_id}/state",
                json={
                    "state": "IN_PROGRESS",
                    "progress": 0.4,
                    "is_saved": True,
                },
            )
            assert resp_state.status_code == 200
            st = resp_state.json()
            assert st["state"] == "IN_PROGRESS"
            assert st["progress"] == 0.4
            assert st["is_saved"] is True

            # 4. POST /api/v1/queue/rebalance
            resp_rebal = await client.post("/api/v1/queue/rebalance")
            assert resp_rebal.status_code == 200
            assert len(resp_rebal.json()["items"]) >= 1

