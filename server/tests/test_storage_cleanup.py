"""Unit and Integration Tests for Storage Cleanup Service."""

from datetime import datetime, timedelta, timezone
from pathlib import Path

import pytest
from httpx import ASGITransport, AsyncClient
from sqlalchemy import select

from app.core.config import AppConfig
from app.main import create_app
from app.models.entities import (
    Article,
    ArticleContent,
    Asset,
    Device,
    Feed,
    ReadingQueue,
    ReadingState,
)
from app.services.cleanup_service import CleanupService
from app.services.feed_service import FeedService


def _make_config(tmp_path: Path, retention_days: int = 30) -> AppConfig:
    config = AppConfig()
    config.storage.database_path = str(tmp_path / "cleanup_test.db")
    config.storage.articles_dir = str(tmp_path / "articles")
    config.storage.media_dir = str(tmp_path / "media")
    config.storage.cache_dir = str(tmp_path / "cache")
    config.storage.thumbnails_dir = str(tmp_path / "thumbnails")
    config.storage.logs_dir = str(tmp_path / "logs")
    config.storage.cleanup_enabled = True
    config.storage.article_retention_days = retention_days
    return config


@pytest.mark.asyncio
async def test_expired_article_cleanup_protects_starred_queued_and_shared_media(tmp_path: Path):
    """Verify expired articles are pruned while protecting starred, queued, and shared media."""
    config = _make_config(tmp_path, retention_days=30)
    app = create_app(config, enable_scheduler=False)

    now = datetime.now(timezone.utc)
    old_date = now - timedelta(days=45)
    recent_date = now - timedelta(days=5)

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            session_factory = app.state.db_manager.session_factory
            articles_dir = Path(config.storage.articles_dir)
            media_dir = Path(config.storage.media_dir)

            shared_img = media_dir / "shared.png"
            exclusive_img = media_dir / "exclusive.png"
            shared_img.write_bytes(b"shared-png-bytes")
            exclusive_img.write_bytes(b"exclusive-png-bytes")

            async with session_factory() as session:
                feed = Feed(url="https://example.com/rss", title="Test Feed")
                device = Device(device_uid="dev-1", name="Device 1", auth_token="tok-1")
                session.add_all([feed, device])
                await session.flush()

                art_expired = Article(
                    feed_id=feed.id,
                    guid="guid-expired",
                    original_url="https://example.com/1",
                    title="Expired Article",
                    published_at=old_date,
                    content_hash="h1",
                    status="processed",
                )
                art_starred = Article(
                    feed_id=feed.id,
                    guid="guid-starred",
                    original_url="https://example.com/2",
                    title="Starred Old Article",
                    published_at=old_date,
                    content_hash="h2",
                    status="processed",
                )
                art_queued = Article(
                    feed_id=feed.id,
                    guid="guid-queued",
                    original_url="https://example.com/3",
                    title="Queued Old Article",
                    published_at=old_date,
                    content_hash="h3",
                    status="processed",
                )
                art_recent = Article(
                    feed_id=feed.id,
                    guid="guid-recent",
                    original_url="https://example.com/4",
                    title="Recent Article",
                    published_at=recent_date,
                    content_hash="h4",
                    status="processed",
                )
                session.add_all([art_expired, art_starred, art_queued, art_recent])
                await session.flush()

                for art in (art_expired, art_starred, art_queued, art_recent):
                    json_file = articles_dir / f"{art.id}.json"
                    json_file.write_text('{"id": ' + str(art.id) + "}", encoding="utf-8")
                    session.add(
                        ArticleContent(
                            article_id=art.id,
                            file_path=str(json_file),
                            byte_size=16,
                        )
                    )

                # Expired article has exclusive_img + shared_img (shared with art_recent)
                session.add_all([
                    Asset(
                        article_id=art_expired.id,
                        asset_type="inline_image",
                        original_url="https://example.com/exclusive.png",
                        local_path=str(exclusive_img),
                        mime_type="image/png",
                        byte_size=19,
                        sha256="sha-exc",
                    ),
                    Asset(
                        article_id=art_expired.id,
                        asset_type="inline_image",
                        original_url="https://example.com/shared.png",
                        local_path=str(shared_img),
                        mime_type="image/png",
                        byte_size=16,
                        sha256="sha-shr",
                    ),
                    Asset(
                        article_id=art_recent.id,
                        asset_type="inline_image",
                        original_url="https://example.com/shared.png",
                        local_path=str(shared_img),
                        mime_type="image/png",
                        byte_size=16,
                        sha256="sha-shr",
                    ),
                ])

                session.add(
                    ReadingState(
                        device_id=device.id,
                        article_id=art_starred.id,
                        state="read",
                        is_starred=True,
                    )
                )
                session.add(
                    ReadingQueue(
                        device_id=device.id,
                        article_id=art_queued.id,
                        queue_type="backlog",
                        sync_status="queued",
                    )
                )
                await session.commit()

                exp_id, star_id, q_id, rec_id = (
                    art_expired.id,
                    art_starred.id,
                    art_queued.id,
                    art_recent.id,
                )

            # Trigger cleanup via admin endpoint
            resp = await client.post("/admin/storage/cleanup")
            assert resp.status_code == 200
            data = resp.json()
            assert data["articles_purged"] == 1
            assert data["json_files_deleted"] == 1
            assert data["media_files_deleted"] == 1

            # Verify disk files
            assert not (articles_dir / f"{exp_id}.json").exists()
            assert (articles_dir / f"{star_id}.json").exists()
            assert (articles_dir / f"{q_id}.json").exists()
            assert (articles_dir / f"{rec_id}.json").exists()

            assert not exclusive_img.exists()
            assert shared_img.exists()  # Protected because art_recent still uses it

            # Verify GUID is preserved with status='purged'
            async with session_factory() as session:
                purged_art = await session.get(Article, exp_id)
                assert purged_art is not None
                assert purged_art.guid == "guid-expired"
                assert purged_art.status == "purged"


@pytest.mark.asyncio
async def test_delete_feed_and_orphan_cleanup(tmp_path: Path):
    """Verify delete_feed cleans disk files and cleanup_orphan_files removes leftovers."""
    config = _make_config(tmp_path, retention_days=30)
    app = create_app(config, enable_scheduler=False)

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            session_factory = app.state.db_manager.session_factory
            cleanup_service: CleanupService = app.state.cleanup_service
            articles_dir = Path(config.storage.articles_dir)
            media_dir = Path(config.storage.media_dir)

            feed_img = media_dir / "feed_only.png"
            orphan_img = media_dir / "orphan.png"
            orphan_json = articles_dir / "999999.json"
            feed_img.write_bytes(b"feed-img")
            orphan_img.write_bytes(b"orphan-img")
            orphan_json.write_text("{}", encoding="utf-8")

            async with session_factory() as session:
                feed = await FeedService.create_feed(
                    session, url="https://example.com/del.xml", title="Del Feed"
                )
                art = Article(
                    feed_id=feed.id,
                    guid="guid-del-1",
                    original_url="https://example.com/del/1",
                    title="Del Article",
                    published_at=datetime.now(timezone.utc),
                    content_hash="hd1",
                    status="processed",
                )
                session.add(art)
                await session.flush()

                art_json = articles_dir / f"{art.id}.json"
                art_json.write_text('{"ok": true}', encoding="utf-8")
                session.add(
                    Asset(
                        article_id=art.id,
                        asset_type="inline_image",
                        original_url="https://example.com/feed_only.png",
                        local_path=str(feed_img),
                        mime_type="image/png",
                        byte_size=8,
                        sha256="sha-feed",
                    )
                )
                await session.commit()
                feed_id = feed.id

            # Delete feed via REST endpoint
            del_resp = await client.delete(f"/api/v1/feeds/{feed_id}")
            assert del_resp.status_code == 204
            assert not art_json.exists()
            assert not feed_img.exists()

            # Orphan files should be removed by orphan cleanup
            async with session_factory() as session:
                orphan_res = await cleanup_service.cleanup_orphan_files(session)
                assert orphan_res["orphan_json_deleted"] == 1
                assert orphan_res["orphan_media_deleted"] == 1
                assert not orphan_json.exists()
                assert not orphan_img.exists()
