"""Comprehensive Unit and Integration Tests for Device Sync Protocol (Phase 6)."""

from datetime import datetime, timedelta, timezone
from pathlib import Path
import pytest
from httpx import ASGITransport, AsyncClient

from app.core.config import AppConfig
from app.models.entities import Article, Asset, Device, Feed, ReadingQueue, ReadingState
from app.models.queue_dto import ReadingStateEnum
from app.main import create_app


@pytest.fixture
def test_config(tmp_path: Path) -> AppConfig:
    db_file = tmp_path / "test_sync.db"
    art_dir = tmp_path / "articles"
    art_dir.mkdir(parents=True, exist_ok=True)
    asset_dir = tmp_path / "assets"
    asset_dir.mkdir(parents=True, exist_ok=True)

    config = AppConfig()
    config.server.environment = "test"
    config.storage.database_path = str(db_file)
    config.storage.articles_dir = str(art_dir)
    config.storage.media_dir = str(asset_dir)
    config.device.pairing_code = "TEST-PAIR-99"
    config.device.sync_window_start = "06:00"
    config.device.sync_window_end = "23:00"
    config.feed_engine.request_timeout_seconds = 1
    return config


@pytest.mark.asyncio
async def test_device_pairing_and_revocation(test_config: AppConfig):
    """Verify pairing with pairing code, device registration, and immediate token revocation."""
    app = create_app(test_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            # 1. Invalid pairing code should fail with 400
            resp = await client.post(
                "/api/v1/device/pair",
                json={
                    "device_uid": "test-papercolor-001",
                    "pairing_code": "WRONG-CODE",
                    "name": "My PaperColor",
                },
            )
            assert resp.status_code == 400

            # 2. Correct pairing code -> Success
            resp = await client.post(
                "/api/v1/device/pair",
                json={
                    "device_uid": "test-papercolor-001",
                    "pairing_code": "TEST-PAIR-99",
                    "name": "My PaperColor",
                },
            )
            assert resp.status_code == 200
            pair_data = resp.json()
            assert pair_data["device_uid"] == "test-papercolor-001"
            assert pair_data["device_id"] > 0
            device_token = pair_data["device_token"]
            assert len(device_token) > 16

            # 3. Unauthenticated request to protected endpoint -> 401
            resp = await client.get("/api/v1/device/bootstrap")
            assert resp.status_code == 401

            # 4. Authenticated bootstrap request with token -> 200
            headers = {"X-Device-Token": device_token}
            resp = await client.get("/api/v1/device/bootstrap", headers=headers)
            assert resp.status_code == 200
            boot_data = resp.json()
            assert "session_token" in boot_data
            assert "latest_manifest_version" in boot_data

            # 5. Revoke token
            resp = await client.post(
                "/api/v1/device/revoke",
                json={"device_id": pair_data["device_id"], "device_uid": "test-papercolor-001"},
            )
            assert resp.status_code == 200
            assert resp.json()["status"] == "revoked"

            # 6. Revoked token must now be rejected with 401
            resp = await client.get("/api/v1/device/bootstrap", headers=headers)
            assert resp.status_code == 401


@pytest.mark.asyncio
async def test_device_manifest_and_incremental_purge(test_config: AppConfig, tmp_path: Path):
    """Verify bootstrap version comparison and incremental manifest diff with purge IDs."""
    app = create_app(test_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory

        # Prepare test feed and 2 articles in queue
        now = datetime.now(timezone.utc)
        async with session_factory() as session:
            device = Device(
                device_uid="dev-diff-01",
                name="Diff Test Device",
                auth_token="token-diff-01",
                firmware_version="v1.0.0",
            )
            feed = Feed(
                title="Test Feed",
                url="https://example.com/feed.xml",
                site_url="https://example.com",
            )
            session.add_all([device, feed])
            await session.commit()
            await session.refresh(device)
            await session.refresh(feed)

            art1 = Article(
                feed_id=feed.id,
                guid="guid-01",
                original_url="https://example.com/art1",
                title="First Article",
                content_hash="hash-art-01",
                published_at=now,
            )
            art2 = Article(
                feed_id=feed.id,
                guid="guid-02",
                original_url="https://example.com/art2",
                title="Second Article",
                content_hash="hash-art-02",
                published_at=now,
            )
            session.add_all([art1, art2])
            await session.commit()
            await session.refresh(art1)
            await session.refresh(art2)

            q1 = ReadingQueue(device_id=device.id, article_id=art1.id, priority=10, sync_status="queued")
            q2 = ReadingQueue(device_id=device.id, article_id=art2.id, priority=20, sync_status="queued")
            session.add_all([q1, q2])
            await session.commit()

        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            headers = {"X-Device-Token": "token-diff-01"}

            # 1. Bootstrap: Device has no version yet
            resp = await client.get("/api/v1/device/bootstrap", headers=headers)
            assert resp.status_code == 200
            boot = resp.json()
            session_token = boot["session_token"]
            current_ver = boot["latest_manifest_version"]
            assert boot["has_incremental_update"] is True

            # 2. Get full manifest
            resp = await client.get(
                f"/api/v1/device/manifest?session_token={session_token}",
                headers=headers,
            )
            assert resp.status_code == 200
            manifest = resp.json()
            assert manifest["manifest_version"] == current_ver
            assert len(manifest["download_items"]) == 2
            assert manifest["purge_article_ids"] == []

            # 3. Complete sync
            resp = await client.post(
                "/api/v1/device/sync/complete",
                json={"session_token": session_token, "committed_manifest_version": current_ver, "downloaded_count": 2},
                headers=headers,
            )
            assert resp.status_code == 200
            assert resp.json()["status"] == "completed"

            # 4. Bootstrap with same version -> has_incremental_update should be False
            resp = await client.get(
                f"/api/v1/device/bootstrap?client_version={current_ver}",
                headers=headers,
            )
            assert resp.status_code == 200
            assert resp.json()["has_incremental_update"] is False

            # 5. Mark art1 as READ and deactivate from queue (simulate finished reading)
            async with session_factory() as session:
                from sqlalchemy import select
                stmt = select(ReadingQueue).where(ReadingQueue.article_id == art1.id)
                q1_obj = (await session.execute(stmt)).scalar_one()
                q1_obj.sync_status = "removed"
                # Add READ state so replenish does not re-add art1
                r_state = ReadingState(
                    device_id=device.id,
                    article_id=art1.id,
                    state="READ",
                    progress=1.0,
                    is_starred=False,
                )
                session.add(r_state)
                await session.commit()

            # 6. Bootstrap again -> has_incremental_update is True because version changed
            resp = await client.get(
                f"/api/v1/device/bootstrap?client_version={current_ver}",
                headers=headers,
            )
            assert resp.status_code == 200
            boot2 = resp.json()
            assert boot2["has_incremental_update"] is True
            new_session_token = boot2["session_token"]
            new_ver = boot2["latest_manifest_version"]
            assert new_ver != current_ver

            # 7. Incremental Manifest with since_version: art1 should appear in purge_article_ids
            resp = await client.get(
                f"/api/v1/device/manifest?session_token={new_session_token}&since_version={current_ver}",
                headers=headers,
            )
            assert resp.status_code == 200
            inc_manifest = resp.json()
            assert art1.id in inc_manifest["purge_article_ids"]
            assert len(inc_manifest["download_items"]) == 1
            assert inc_manifest["download_items"][0]["article_id"] == art2.id


@pytest.mark.asyncio
async def test_offline_reading_state_batch_conflict_resolution(test_config: AppConfig):
    """Verify monotonic progress, READ state irrevocability, and bookmark preservation."""
    app = create_app(test_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        now = datetime.now(timezone.utc)

        async with session_factory() as session:
            device = Device(
                device_uid="dev-batch-01",
                name="Batch Device",
                auth_token="token-batch-01",
            )
            feed = Feed(title="State Feed", url="https://example.com/state.xml")
            session.add_all([device, feed])
            await session.commit()
            await session.refresh(device)
            await session.refresh(feed)

            art1 = Article(
                feed_id=feed.id,
                guid="art-batch-1",
                original_url="https://example.com/art1",
                title="Article 1",
                content_hash="h1",
                published_at=now,
            )
            art2 = Article(
                feed_id=feed.id,
                guid="art-batch-2",
                original_url="https://example.com/art2",
                title="Article 2",
                content_hash="h2",
                published_at=now,
            )
            session.add_all([art1, art2])
            await session.commit()
            await session.refresh(art1)
            await session.refresh(art2)

            art1_id, art2_id = art1.id, art2.id

        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            headers = {"X-Device-Token": "token-batch-01"}

            # Batch 1: art1 read 60%, starred=True; art2 read 100% (READ)
            resp = await client.post(
                "/api/v1/device/reading-state/batch",
                headers=headers,
                json={
                    "states": [
                        {
                            "article_id": art1_id,
                            "state": "IN_PROGRESS",
                            "progress": 0.60,
                            "is_saved": True,
                            "reading_duration_seconds": 90,
                            "last_read_at": now.isoformat(),
                        },
                        {
                            "article_id": art2_id,
                            "state": "READ",
                            "progress": 1.0,
                            "is_saved": False,
                            "reading_duration_seconds": 180,
                            "last_read_at": now.isoformat(),
                        },
                    ]
                },
            )
            assert resp.status_code == 200
            b1 = resp.json()
            assert b1["committed_count"] == 2

            # Batch 2: Conflict & Monotonic progress test
            # Try to push art1 with lower progress (0.40) -> Server must reject lower progress, keeping 0.60
            # Try to revert art2 from READ to IN_PROGRESS -> Server must retain READ
            resp = await client.post(
                "/api/v1/device/reading-state/batch",
                headers=headers,
                json={
                    "states": [
                        {
                            "article_id": art1_id,
                            "state": "IN_PROGRESS",
                            "progress": 0.40,  # Lower than 0.60
                            "is_saved": False,  # Once saved, should stay saved unless explicitly cleared
                            "reading_duration_seconds": 30,
                            "last_read_at": (now + timedelta(seconds=10)).isoformat(),
                        },
                        {
                            "article_id": art2_id,
                            "state": "IN_PROGRESS",  # Illegal reversion from READ
                            "progress": 0.50,
                            "is_saved": True,
                            "reading_duration_seconds": 20,
                            "last_read_at": (now + timedelta(seconds=10)).isoformat(),
                        },
                    ]
                },
            )
            assert resp.status_code == 200

            # Verify persisted states directly in DB
            async with session_factory() as session:
                from sqlalchemy import select
                s1 = (await session.execute(select(ReadingState).where(ReadingState.article_id == art1_id))).scalar_one()
                s2 = (await session.execute(select(ReadingState).where(ReadingState.article_id == art2_id))).scalar_one()

                # art1 progress kept at 0.60 (monotonic), is_starred kept True
                assert s1.progress == 0.60
                assert s1.is_starred is True
                assert s1.state == "IN_PROGRESS"

                # art2 state preserved as READ (READ takes precedence)
                assert s2.state == "READ"
                assert s2.progress == 1.0
                assert s2.is_starred is True  # newly saved


@pytest.mark.asyncio
async def test_asset_http_range_and_path_traversal_protection(test_config: AppConfig, tmp_path: Path):
    """Verify HTTP Range partial content (206) and path traversal protection."""
    app = create_app(test_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        asset_storage_dir = Path(test_config.storage.media_dir)

        # Create dummy asset file
        sample_file = asset_storage_dir / "sample.bin"
        payload_bytes = b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        sample_file.write_bytes(payload_bytes)

        now = datetime.now(timezone.utc)
        async with session_factory() as session:
            device = Device(device_uid="dev-range", name="Range Device", auth_token="token-range")
            feed = Feed(title="Asset Feed", url="https://example.com/asset.xml")
            session.add_all([device, feed])
            await session.commit()
            await session.refresh(feed)

            art = Article(
                feed_id=feed.id,
                guid="guid-asset",
                original_url="https://example.com/art",
                title="Art Asset",
                content_hash="h-art",
                published_at=now,
            )
            session.add(art)
            await session.commit()
            await session.refresh(art)

            asset = Asset(
                article_id=art.id,
                asset_type="inline_image",
                original_url="https://example.com/sample.png",
                local_path=str(sample_file),
                mime_type="application/octet-stream",
                byte_size=len(payload_bytes),
                sha256="dummy-hash",
            )
            session.add(asset)
            await session.commit()
            await session.refresh(asset)
            asset_id = asset.id

        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            headers = {"X-Device-Token": "token-range"}

            # 1. Full content download
            resp = await client.get(f"/api/v1/assets/{asset_id}", headers=headers)
            assert resp.status_code == 200
            assert resp.content == payload_bytes

            # 2. HTTP Range Partial Download (bytes=0-9)
            range_headers = {"X-Device-Token": "token-range", "Range": "bytes=0-9"}
            resp = await client.get(f"/api/v1/assets/{asset_id}", headers=range_headers)
            assert resp.status_code == 206
            assert resp.content == b"0123456789"
            assert resp.headers.get("content-range") == f"bytes 0-9/{len(payload_bytes)}"

            # 3. HTTP Range Suffix (bytes=31-35)
            range_headers = {"X-Device-Token": "token-range", "Range": "bytes=31-35"}
            resp = await client.get(f"/api/v1/assets/{asset_id}", headers=range_headers)
            assert resp.status_code == 206
            assert resp.content == b"VWXYZ"

            # 4. Path traversal attempt via forged asset file_path
            async with session_factory() as session:
                evil_asset = Asset(
                    article_id=art.id,
                    asset_type="inline_image",
                    original_url="https://evil.com/leak.png",
                    local_path="../../windows/system32/cmd.exe",
                    mime_type="application/octet-stream",
                    byte_size=100,
                    sha256="evil-hash",
                )
                session.add(evil_asset)
                await session.commit()
                await session.refresh(evil_asset)
                evil_id = evil_asset.id

            resp = await client.get(f"/api/v1/assets/{evil_id}", headers=headers)
            # Path traversal must be blocked and rejected (403 or 404)
            assert resp.status_code in (403, 404)


@pytest.mark.asyncio
async def test_sync_now_endpoint(test_config: AppConfig):
    """Verify /api/v1/sync/now initiates pipeline and returns execution summary."""
    app = create_app(test_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory

        async with session_factory() as session:
            device = Device(device_uid="dev-syncnow", name="SyncNow Device", auth_token="token-syncnow")
            feed = Feed(title="Active Feed", url="https://example.com/sync.xml")
            session.add_all([device, feed])
            await session.commit()

        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            headers = {"X-Device-Token": "token-syncnow"}
            resp = await client.post("/api/v1/sync/now", headers=headers)
            assert resp.status_code == 200
            data = resp.json()
            assert data["status"] in ("completed", "failed")
            assert "latest_manifest_version" in data


@pytest.mark.asyncio
async def test_get_article_triggers_media_processing(test_config: AppConfig, monkeypatch):
    """Verify ArticleService.get_article() extracts missing JSON and converts remote images to /api/v1/assets/{id}."""
    from io import BytesIO
    from PIL import Image
    from app.services.article_extractor import ExtractionResult

    img_buf = BytesIO()
    Image.new("RGB", (60, 40), color=(200, 50, 50)).save(img_buf, format="PNG")
    fake_png = img_buf.getvalue()

    app = create_app(test_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        now = datetime.now(timezone.utc)

        async with session_factory() as session:
            feed = Feed(title="Media Feed", url="https://example.com/media.xml")
            session.add(feed)
            await session.commit()
            await session.refresh(feed)

            art = Article(
                feed_id=feed.id,
                guid="guid-get-art-media",
                original_url="https://example.com/post-media",
                title="Article With Image",
                published_at=now,
                summary="<p>Summary text</p>",
                content_hash="init-hash-media",
                status="pending",
            )
            session.add(art)
            await session.commit()
            await session.refresh(art)
            art_id = art.id

        async def fake_extract(*args, **kwargs):
            return ExtractionResult(
                title="Article With Image",
                html_content='<p>Hello world</p><img src="https://cdn.example.com/photo.png" alt="pic" />',
                content_status="FULL",
            )

        async def fake_download(url, proxy_policy="default", custom_proxy_url=None):
            return fake_png

        monkeypatch.setattr(app.state.article_extractor, "extract", fake_extract)
        monkeypatch.setattr(app.state.media_service, "download_image_bytes", fake_download)

        async with session_factory() as session:
            dto = await app.state.article_service.get_article(session, art_id)

        img_blocks = [b for b in dto.content_blocks if getattr(b, "type", None) == "image" and b.alt == "pic"]
        assert len(img_blocks) == 1
        assert img_blocks[0].src.startswith("/api/v1/assets/")


@pytest.mark.asyncio
async def test_background_media_process_extracts_missing_json(test_config: AppConfig, monkeypatch):
    """Verify SyncService._safe_background_media_process() extracts pending article JSON before processing media."""
    from io import BytesIO
    from PIL import Image
    from sqlalchemy import select
    from app.services.article_extractor import ExtractionResult

    img_buf = BytesIO()
    Image.new("RGB", (60, 40), color=(40, 120, 220)).save(img_buf, format="PNG")
    fake_png = img_buf.getvalue()

    app = create_app(test_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        now = datetime.now(timezone.utc)

        async with session_factory() as session:
            feed = Feed(title="BG Feed", url="https://example.com/bg.xml")
            session.add(feed)
            await session.commit()
            await session.refresh(feed)

            art = Article(
                feed_id=feed.id,
                guid="guid-bg-extract-media",
                original_url="https://example.com/post-bg",
                title="Pending Article In Queue",
                published_at=now,
                summary="<p>Summary</p>",
                content_hash="init-hash-bg",
                status="pending",
            )
            session.add(art)
            await session.commit()
            await session.refresh(art)
            art_id = art.id

        async def fake_extract(*args, **kwargs):
            return ExtractionResult(
                title="Pending Article In Queue",
                html_content='<p>Body</p><img src="https://cdn.example.com/bg.png" alt="bgpic" />',
                content_status="FULL",
            )

        async def fake_download(url, proxy_policy="default", custom_proxy_url=None):
            return fake_png

        monkeypatch.setattr(app.state.article_extractor, "extract", fake_extract)
        monkeypatch.setattr(app.state.media_service, "download_image_bytes", fake_download)

        # Should not raise "Article document {id}.json not found on disk"
        await app.state.sync_service._safe_background_media_process(art_id)

        dto = app.state.article_storage.read_article_json(art_id)
        assert dto is not None
        img_blocks = [b for b in dto.content_blocks if getattr(b, "type", None) == "image" and b.alt == "bgpic"]
        assert len(img_blocks) == 1
        assert img_blocks[0].src.startswith("/api/v1/assets/")

        async with session_factory() as session:
            assets = (await session.execute(select(Asset).where(Asset.article_id == art_id))).scalars().all()
            assert any(a.asset_type == "inline_image" for a in assets)
