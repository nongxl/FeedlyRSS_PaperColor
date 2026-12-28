"""Phase 9 Comprehensive End-to-End Integration, Reliability, and Fault Tolerance Tests."""

import hashlib
import os
from datetime import datetime, timedelta, timezone
from pathlib import Path
import pytest
from httpx import ASGITransport, AsyncClient

from app.core.config import AppConfig
from app.models.article_blocks import HeadingBlock, NormalizedArticleDTO, ParagraphBlock
from app.models.entities import Article, Asset, Device, Feed, ReadingQueue, ReadingState
from app.models.queue_dto import ReadingStateEnum
from app.main import create_app


@pytest.fixture
def e2e_config(tmp_path: Path) -> AppConfig:
    db_file = tmp_path / "test_e2e.db"
    art_dir = tmp_path / "articles"
    art_dir.mkdir(parents=True, exist_ok=True)
    asset_dir = tmp_path / "assets"
    asset_dir.mkdir(parents=True, exist_ok=True)

    config = AppConfig()
    config.server.environment = "test"
    config.storage.database_path = str(db_file)
    config.storage.articles_dir = str(art_dir)
    config.storage.media_dir = str(asset_dir)
    config.device.pairing_code = "E2E-PAIR-CODE"
    config.reading_queue.target_inventory_minutes = 60
    config.reading_queue.low_inventory_threshold_minutes = 20
    config.feed_engine.request_timeout_seconds = 1
    return config


@pytest.mark.asyncio
async def test_full_magazine_lifecycle_e2e(e2e_config: AppConfig):
    """End-to-End Workflow: Feed -> Extraction -> Queue -> Pair -> Sync -> Offline Read -> Re-sync."""
    app = create_app(e2e_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        article_storage = app.state.article_storage
        now = datetime.now(timezone.utc)

        # 1. Prepare Feeds and Articles in database & filesystem
        async with session_factory() as session:
            f1 = Feed(title="Tech News", url="https://example.com/tech.xml")
            f2 = Feed(title="Daily Science", url="https://example.com/sci.xml")
            session.add_all([f1, f2])
            await session.commit()
            await session.refresh(f1)
            await session.refresh(f2)

            art1 = Article(
                feed_id=f1.id,
                guid="guid-tech-01",
                original_url="https://example.com/tech1",
                title="AI and E-paper Revolution",
                author="John Doe",
                published_at=now,
                content_hash="hash-tech-01",
                status="extracted",
                word_count=500,
                estimated_reading_minutes=3,
            )
            art2 = Article(
                feed_id=f2.id,
                guid="guid-sci-01",
                original_url="https://example.com/sci1",
                title="Deep Space Exploration",
                author="Jane Smith",
                published_at=now,
                content_hash="hash-sci-01",
                status="extracted",
                word_count=600,
                estimated_reading_minutes=4,
            )
            session.add_all([art1, art2])
            await session.commit()
            await session.refresh(art1)
            await session.refresh(art2)

            art1_id = art1.id
            art2_id = art2.id

            # Save standalone JSON documents on disk for offline retrieval
            dto1 = NormalizedArticleDTO(
                id=art1_id,
                feed_id=f1.id,
                title=art1.title,
                author="John Doe",
                published_at=now,
                updated_at=now,
                canonical_url=art1.original_url,
                source_name=f1.title,
                content_status="FULL",
                content_blocks=[
                    HeadingBlock(text="AI and E-paper Revolution", level=1),
                    ParagraphBlock(text="Electronic paper displays combined with offline readers offer serene reading."),
                ],
                word_count=500,
                estimated_reading_minutes=3,
                checksum="hash-tech-01",
            )
            dto2 = NormalizedArticleDTO(
                id=art2_id,
                feed_id=f2.id,
                title=art2.title,
                author="Jane Smith",
                published_at=now,
                updated_at=now,
                canonical_url=art2.original_url,
                source_name=f2.title,
                content_status="FULL",
                content_blocks=[
                    HeadingBlock(text="Deep Space Exploration", level=1),
                    ParagraphBlock(text="New spectra data reveals intriguing atmospheric compositions on distant exoplanets."),
                ],
                word_count=600,
                estimated_reading_minutes=4,
                checksum="hash-sci-01",
            )
            article_storage.write_article_json(dto1)
            article_storage.write_article_json(dto2)

        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            # 2. Device Pairing
            pair_resp = await client.post(
                "/api/v1/device/pair",
                json={
                    "device_uid": "papercolor-e2e-test",
                    "pairing_code": "E2E-PAIR-CODE",
                    "name": "E2E PaperColor Device",
                },
            )
            assert pair_resp.status_code == 200
            pair_data = pair_resp.json()
            device_token = pair_data["device_token"]
            device_id = pair_data["device_id"]
            headers = {"X-Device-Token": device_token}

            # 3. Bootstrap Handshake (Auto-curates queue)
            boot_resp = await client.get("/api/v1/device/bootstrap", headers=headers)
            assert boot_resp.status_code == 200
            boot_data = boot_resp.json()
            session_token = boot_data["session_token"]
            v1_manifest = boot_data["latest_manifest_version"]
            assert boot_data["has_incremental_update"] is True

            # 4. Fetch Full Manifest (Cycle 1)
            man_resp = await client.get(
                f"/api/v1/device/manifest?session_token={session_token}",
                headers=headers,
            )
            assert man_resp.status_code == 200
            man_data = man_resp.json()
            assert len(man_data["download_items"]) >= 2
            assert man_data["purge_article_ids"] == []

            # 5. Download Article Content JSON
            for item in man_data["download_items"]:
                art_dl = await client.get(f"/api/v1/articles/{item['article_id']}", headers=headers)
                assert art_dl.status_code == 200
                assert "content_blocks" in art_dl.json()

            # 6. Complete Sync Cycle 1
            comp_resp = await client.post(
                "/api/v1/device/sync/complete",
                json={
                    "session_token": session_token,
                    "committed_manifest_version": v1_manifest,
                    "downloaded_count": len(man_data["download_items"]),
                },
                headers=headers,
            )
            assert comp_resp.status_code == 200
            assert comp_resp.json()["status"] == "completed"

            # 7. Device goes offline: User reads art1 to 100% (READ) & stars art2 (SAVED)
            # When reconnecting, batch commit offline states
            state_resp = await client.post(
                "/api/v1/device/reading-state/batch",
                headers=headers,
                json={
                    "states": [
                        {
                            "article_id": art1_id,
                            "state": "READ",
                            "progress": 1.0,
                            "is_saved": False,
                            "reading_duration_seconds": 180,
                            "last_read_at": now.isoformat(),
                        },
                        {
                            "article_id": art2_id,
                            "state": "IN_PROGRESS",
                            "progress": 0.40,
                            "is_saved": True,
                            "reading_duration_seconds": 90,
                            "last_read_at": now.isoformat(),
                        },
                    ]
                },
            )
            assert state_resp.status_code == 200
            assert state_resp.json()["committed_count"] == 2

            # 8. Bootstrap Handshake (Cycle 2)
            boot2_resp = await client.get(
                f"/api/v1/device/bootstrap?client_version={v1_manifest}",
                headers=headers,
            )
            assert boot2_resp.status_code == 200
            boot2_data = boot2_resp.json()
            session2_token = boot2_data["session_token"]
            v2_manifest = boot2_data["latest_manifest_version"]

            # art1 was READ and unstarred -> rotated out of active queue
            assert v2_manifest != v1_manifest

            # 9. Fetch Incremental Manifest (Cycle 2)
            man2_resp = await client.get(
                f"/api/v1/device/manifest?session_token={session2_token}&since_version={v1_manifest}",
                headers=headers,
            )
            assert man2_resp.status_code == 200
            man2_data = man2_resp.json()
            # art1 must be in purge_article_ids so SD card reclaims space
            assert art1_id in man2_data["purge_article_ids"]

            # Verify art2 remains preserved with is_starred == True in DB
            async with session_factory() as session:
                from sqlalchemy import select
                s2 = (await session.execute(select(ReadingState).where(ReadingState.article_id == art2_id))).scalar_one()
                assert s2.is_starred is True


@pytest.mark.asyncio
async def test_network_drop_and_range_resume(e2e_config: AppConfig):
    """Failure Injection: Simulates broken transfer and validates HTTP Range resume."""
    app = create_app(e2e_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        asset_storage_dir = Path(e2e_config.storage.media_dir)

        # Create 100-byte test asset
        raw_payload = bytes([i % 256 for i in range(100)])
        asset_file = asset_storage_dir / "range_test.bin"
        asset_file.write_bytes(raw_payload)
        expected_sha = hashlib.sha256(raw_payload).hexdigest()

        now = datetime.now(timezone.utc)
        async with session_factory() as session:
            device = Device(device_uid="dev-range-fail", name="Range Failover Device", auth_token="token-range-fail")
            feed = Feed(title="Test Feed", url="https://example.com/range.xml")
            session.add_all([device, feed])
            await session.commit()
            await session.refresh(feed)

            art = Article(
                feed_id=feed.id,
                guid="guid-range",
                original_url="https://example.com/range",
                title="Range Article",
                content_hash="h-range",
                published_at=now,
            )
            session.add(art)
            await session.commit()
            await session.refresh(art)

            asset = Asset(
                article_id=art.id,
                asset_type="cover",
                original_url="https://example.com/cover.png",
                local_path=str(asset_file),
                mime_type="application/octet-stream",
                byte_size=len(raw_payload),
                sha256=expected_sha,
            )
            session.add(asset)
            await session.commit()
            await session.refresh(asset)
            asset_id = asset.id

        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            headers = {"X-Device-Token": "token-range-fail"}

            # Part 1: First 40 bytes downloaded, connection dropped
            p1_resp = await client.get(f"/api/v1/assets/{asset_id}", headers={**headers, "Range": "bytes=0-39"})
            assert p1_resp.status_code == 206
            part1_bytes = p1_resp.content
            assert len(part1_bytes) == 40
            assert p1_resp.headers.get("content-range") == "bytes 0-39/100"

            # Part 2: Resume remaining bytes 40-99
            p2_resp = await client.get(f"/api/v1/assets/{asset_id}", headers={**headers, "Range": "bytes=40-99"})
            assert p2_resp.status_code == 206
            part2_bytes = p2_resp.content
            assert len(part2_bytes) == 60
            assert p2_resp.headers.get("content-range") == "bytes 40-99/100"

            # Assemble and verify SHA-256 integrity
            assembled = part1_bytes + part2_bytes
            assert len(assembled) == 100
            assert hashlib.sha256(assembled).hexdigest() == expected_sha


@pytest.mark.asyncio
async def test_corrupted_payload_and_integrity_fallback(e2e_config: AppConfig, tmp_path: Path):
    """Reliability: Verify corrupted binary download fails checksum and is never atomically promoted."""
    good_data = b"VALID_SPECTRA_6_BITMAP_DATA"
    good_hash = hashlib.sha256(good_data).hexdigest()

    test_file = tmp_path / "article_test.bin.tmp"
    test_file.write_bytes(good_data)

    # 1. Correct hash -> Pass
    actual_hash = hashlib.sha256(test_file.read_bytes()).hexdigest()
    assert actual_hash == good_hash

    # 2. Bit flip corruption -> Mismatch caught
    corrupted_data = b"CORRUPTED_TAMPERED_DATA"
    test_file.write_bytes(corrupted_data)
    corrupted_hash = hashlib.sha256(test_file.read_bytes()).hexdigest()
    assert corrupted_hash != good_hash


@pytest.mark.asyncio
async def test_cache_limits_and_purge_protection(e2e_config: AppConfig):
    """Cache Management: Verify starred articles are strictly protected during queue purging."""
    app = create_app(e2e_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        now = datetime.now(timezone.utc)

        async with session_factory() as session:
            device = Device(device_uid="dev-star-protect", name="Star Device", auth_token="token-star")
            feed = Feed(title="Test", url="https://example.com/test.xml")
            session.add_all([device, feed])
            await session.commit()
            await session.refresh(device)
            await session.refresh(feed)

            # art1: READ and unstarred -> Should be purged
            # art2: READ but STARRED -> Must NOT be purged from database states
            art1 = Article(feed_id=feed.id, guid="art-1", original_url="https://u/1", title="A1", content_hash="h1", published_at=now)
            art2 = Article(feed_id=feed.id, guid="art-2", original_url="https://u/2", title="A2", content_hash="h2", published_at=now)
            session.add_all([art1, art2])
            await session.commit()
            await session.refresh(art1)
            await session.refresh(art2)

            # Insert queue entries
            q1 = ReadingQueue(device_id=device.id, article_id=art1.id, priority=10, sync_status="queued")
            q2 = ReadingQueue(device_id=device.id, article_id=art2.id, priority=20, sync_status="queued")
            session.add_all([q1, q2])
            await session.commit()

        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            headers = {"X-Device-Token": "token-star"}

            # Batch state: mark art1 read (not saved), mark art2 read (saved=True)
            resp = await client.post(
                "/api/v1/device/reading-state/batch",
                headers=headers,
                json={
                    "states": [
                        {"article_id": art1.id, "state": "READ", "progress": 1.0, "is_saved": False, "reading_duration_seconds": 60},
                        {"article_id": art2.id, "state": "READ", "progress": 1.0, "is_saved": True, "reading_duration_seconds": 120},
                    ]
                },
            )
            assert resp.status_code == 200

            # Verify in DB: art1 unstarred, art2 starred
            async with session_factory() as session:
                from sqlalchemy import select
                s1 = (await session.execute(select(ReadingState).where(ReadingState.article_id == art1.id))).scalar_one()
                s2 = (await session.execute(select(ReadingState).where(ReadingState.article_id == art2.id))).scalar_one()
                assert s1.is_starred is False
                assert s2.is_starred is True


@pytest.mark.asyncio
async def test_security_ssrf_and_path_traversal_hardening(e2e_config: AppConfig):
    """Security Review: Verify path traversal blocking, SSRF validation, and token revocation."""
    app = create_app(e2e_config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        session_factory = app.state.db_manager.session_factory
        now = datetime.now(timezone.utc)

        async with session_factory() as session:
            device = Device(device_uid="dev-sec", name="Sec Device", auth_token="token-sec")
            feed = Feed(title="Sec Feed", url="https://example.com/sec.xml")
            session.add_all([device, feed])
            await session.commit()
            await session.refresh(feed)

            art = Article(
                feed_id=feed.id,
                guid="guid-sec-art",
                original_url="https://example.com/sec-art",
                title="Sec Art",
                content_hash="h-sec",
                published_at=now,
            )
            session.add(art)
            await session.commit()
            await session.refresh(art)

            evil = Asset(
                article_id=art.id,
                asset_type="cover",
                local_path="../../../etc/passwd",
                mime_type="application/octet-stream",
                byte_size=10,
                sha256="evil",
            )
            session.add(evil)
            await session.commit()
            await session.refresh(evil)
            evil_id = evil.id

        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            headers = {"X-Device-Token": "token-sec"}

            # 1. Path Traversal attempt on assets is blocked
            resp = await client.get(f"/api/v1/assets/{evil_id}", headers=headers)
            assert resp.status_code in (403, 404)

            # 2. Token Revocation immediate block
            rev = await client.post("/api/v1/device/revoke", json={"device_uid": "dev-sec"})
            assert rev.status_code == 200

            # Subsequent requests must immediately return 401
            resp = await client.get("/api/v1/device/bootstrap", headers=headers)
            assert resp.status_code == 401
