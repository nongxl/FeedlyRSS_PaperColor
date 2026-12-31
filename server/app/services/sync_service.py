"""Device Synchronization Protocol and State Conflict Resolution Service."""

from __future__ import annotations

import asyncio
import hashlib
import logging
import secrets
import uuid
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional, Set, Tuple
from fastapi import HTTPException
from sqlalchemy import delete, select
from sqlalchemy.ext.asyncio import AsyncSession, async_sessionmaker

from app.core.config import AppConfig
from app.models.entities import Article, Asset, Device, Feed, ReadingQueue, ReadingState, SyncSession
from app.models.queue_dto import ReadingStateEnum
from app.models.sync_dto import (
    BatchStateSyncRequest,
    BatchStateSyncResponse,
    BootstrapResponse,
    DevicePairRequest,
    DevicePairResponse,
    IncrementalManifestResponse,
    SyncAssetItem,
    SyncCompleteRequest,
    SyncManifestItem,
    SyncNowResponse,
)
from app.services.queue_service import QueueService
from app.utils.zh_convert import to_simplified
from typing import TYPE_CHECKING
if TYPE_CHECKING:
    from app.services.media_service import MediaService

logger = logging.getLogger("paperfeed.sync_service")


def _ensure_utc(dt: Optional[datetime]) -> Optional[datetime]:
    if dt is None:
        return None
    if dt.tzinfo is None:
        return dt.replace(tzinfo=timezone.utc)
    return dt.astimezone(timezone.utc)


class SyncService:
    """Implements Phase 6 Device Synchronization Protocol."""

    def __init__(
        self,
        config: AppConfig,
        queue_service: QueueService,
        media_service: Optional[MediaService] = None,
        session_factory: Optional[async_sessionmaker[AsyncSession]] = None,
        article_service: Optional[Any] = None,
    ):
        self.config = config
        self.queue_service = queue_service
        self.media_service = media_service
        self.session_factory = session_factory
        self.article_service = article_service
        self._media_db_lock = asyncio.Semaphore(1)
        self._pending_media_ids: Set[int] = set()

    @staticmethod
    def compute_manifest_version(items: List[Tuple[Article, ReadingQueue]]) -> str:
        """Compute deterministic version hash from ordered article IDs and content checksums."""
        if not items:
            return "hash-empty-queue"
        raw_seed = "|".join([f"{art.id}:{art.content_hash}:{q.priority}" for art, q in items])
        digest = hashlib.sha256(raw_seed.encode("utf-8")).hexdigest()[:16]
        return f"hash-{digest}"

    async def pair_device(
        self,
        session: AsyncSession,
        req: DevicePairRequest,
    ) -> DevicePairResponse:
        """Register a new device or pair via pairing code."""
        # Validate pairing code if configured
        if self.config.device.pairing_code:
            if not req.pairing_code or req.pairing_code.strip() != self.config.device.pairing_code.strip():
                raise HTTPException(status_code=400, detail="Invalid or missing pairing code.")

        stmt = select(Device).where(Device.device_uid == req.device_uid)
        existing = (await session.execute(stmt)).scalar_one_or_none()

        if existing:
            if existing.is_revoked:
                # Re-activate revoked device with a fresh token
                existing.is_revoked = False
                existing.auth_token = secrets.token_urlsafe(32)
                await session.commit()
                return DevicePairResponse(
                    device_id=existing.id,
                    device_uid=existing.device_uid,
                    device_token=existing.auth_token,
                    name=existing.name,
                    pairing_status="paired",
                )
            return DevicePairResponse(
                device_id=existing.id,
                device_uid=existing.device_uid,
                device_token=existing.auth_token,
                name=existing.name,
                pairing_status="already_paired",
            )

        new_token = req.initial_token or secrets.token_urlsafe(32)
        device = Device(
            device_uid=req.device_uid,
            name=req.name or "M5Stack PaperColor",
            auth_token=new_token,
            pairing_code=req.pairing_code,
            is_revoked=False,
            last_seen_at=datetime.now(timezone.utc),
        )
        session.add(device)
        await session.commit()
        await session.refresh(device)

        return DevicePairResponse(
            device_id=device.id,
            device_uid=device.device_uid,
            device_token=device.auth_token,
            name=device.name,
            pairing_status="paired",
        )

    async def revoke_device(
        self,
        session: AsyncSession,
        device_id: Optional[int] = None,
        device_uid: Optional[str] = None,
    ) -> bool:
        """Revoke device credentials immediately."""
        stmt = select(Device)
        if device_id:
            stmt = stmt.where(Device.id == device_id)
        elif device_uid:
            stmt = stmt.where(Device.device_uid == device_uid)
        else:
            return False

        device = (await session.execute(stmt)).scalar_one_or_none()
        if not device:
            return False

        device.is_revoked = True
        await session.commit()
        return True

    async def bootstrap_device(
        self,
        session: AsyncSession,
        device: Device,
        client_version: Optional[str] = None,
    ) -> BootstrapResponse:
        """Handshake with device and initiate sync session."""
        now = datetime.now(timezone.utc)
        device.last_seen_at = now

        # Auto-replenish queue if low
        manifest_dto = await self.queue_service.replenish_queue(session, device.id, force=False)

        # Query active queue items to compute current manifest hash
        q_stmt = (
            select(Article, ReadingQueue)
            .join(ReadingQueue, ReadingQueue.article_id == Article.id)
            .where(
                ReadingQueue.device_id == device.id,
                ReadingQueue.sync_status != "removed",
            )
            .order_by(ReadingQueue.priority.desc(), Article.id.asc())
        )
        queue_records = (await session.execute(q_stmt)).all()
        current_version = self.compute_manifest_version([(art, q) for art, q in queue_records])

        # Create SyncSession audit entry
        session_token = f"sess-{uuid.uuid4().hex[:12]}"
        sync_session = SyncSession(
            device_id=device.id,
            session_token=session_token,
            client_version=client_version or device.current_manifest_version,
            status="active",
            started_at=now,
        )
        session.add(sync_session)
        await session.commit()

        has_update = (client_version != current_version)

        return BootstrapResponse(
            server_version="0.1.0",
            api_version="v1",
            server_time=now.isoformat(),
            session_token=session_token,
            latest_manifest_version=current_version,
            has_incremental_update=has_update,
            device={
                "id": device.id,
                "name": device.name,
                "storage_limit_mb": device.storage_limit_mb,
                "firmware_version": device.firmware_version,
            },
            queue_summary={
                "total_articles": manifest_dto.inventory.total_articles,
                "total_reading_minutes": manifest_dto.inventory.total_reading_minutes,
                "fresh_count": manifest_dto.inventory.fresh_count,
                "backlog_count": manifest_dto.inventory.backlog_count,
            },
            configuration={
                "sync_batch_size": self.config.device.sync_batch_size,
                "target_reading_minutes": self.config.reading_queue.target_inventory_minutes,
            },
        )

    async def get_incremental_manifest(
        self,
        session: AsyncSession,
        device: Device,
        session_token: str,
        since_version: Optional[str] = None,
    ) -> IncrementalManifestResponse:
        """Compute delta between device's local version and current magazine issue."""
        # Ensure queue is replenished if states uploaded earlier in this sync depleted inventory
        await self.queue_service.replenish_queue(session, device.id, force=False)

        # Query active queue items
        q_stmt = (
            select(Article, ReadingQueue, Feed)
            .join(ReadingQueue, ReadingQueue.article_id == Article.id)
            .join(Feed, Article.feed_id == Feed.id)
            .where(
                ReadingQueue.device_id == device.id,
                ReadingQueue.sync_status != "removed",
            )
            .order_by(ReadingQueue.priority.desc(), Article.id.asc())
        )
        records = (await session.execute(q_stmt)).all()

        current_version = self.compute_manifest_version([(art, q) for art, q, _ in records])
        active_article_ids = {art.id for art, _, _ in records}

        # Query all assets belonging to active articles
        assets_stmt = select(Asset).where(Asset.article_id.in_(list(active_article_ids)))
        assets_res = await session.execute(assets_stmt)
        assets_map: Dict[int, List[Asset]] = {}
        for a in assets_res.scalars().all():
            assets_map.setdefault(a.article_id, []).append(a)

        # Schedule serialized background media processing if any active article lacks JSON,
        # lacks assets, or still has unprocessed remote http(s) image URLs in its JSON document,
        # without blocking the device manifest HTTP response.
        if self.media_service and active_article_ids:
            unprocessed_ids = [
                art.id for art, _, _ in records
                if self._article_needs_media_prep(art.id, assets_map)
                and art.id not in self._pending_media_ids
            ]
            if unprocessed_ids:
                logger.info("Found %d articles needing background media processing", len(unprocessed_ids))
                for aid in unprocessed_ids:
                    self._pending_media_ids.add(aid)
                asyncio.create_task(self._run_background_media_batch(unprocessed_ids))

        download_items: List[SyncManifestItem] = []
        is_incremental = bool(since_version and since_version != current_version)

        # Purge list: articles previously synced to device that are now marked read / dismissed
        p_stmt = select(ReadingState.article_id).where(
            ReadingState.device_id == device.id,
            ReadingState.state.in_([ReadingStateEnum.READ.value, ReadingStateEnum.DISMISSED.value]),
            ReadingState.is_starred == False,  # noqa: E712
        )
        purge_ids: List[int] = list((await session.execute(p_stmt)).scalars().all())

        # If since_version is identical to current version and no purge items, no updates needed
        if since_version == current_version and not purge_ids:
            return IncrementalManifestResponse(
                session_token=session_token,
                manifest_version=current_version,
                is_incremental=True,
                total_active_articles=len(records),
                download_items=[],
                purge_article_ids=[],
            )

        # Assemble items
        for art, q, feed in records:
            art_assets = [
                SyncAssetItem(
                    asset_id=ast.id,
                    asset_type=ast.asset_type,
                    sha256=ast.sha256,
                    byte_size=ast.byte_size,
                    width=ast.width,
                    height=ast.height,
                )
                for ast in assets_map.get(art.id, [])
            ]
            download_items.append(
                SyncManifestItem(
                    article_id=art.id,
                    title=to_simplified(art.title) or art.title,
                    feed_title=to_simplified(feed.title) or feed.title,
                    content_version=art.content_hash,
                    estimated_reading_minutes=max(1, art.estimated_reading_minutes),
                    priority=q.priority,
                    queue_type=q.queue_type,
                    published_at=art.published_at.isoformat(),
                    assets=art_assets,
                )
            )

        return IncrementalManifestResponse(
            session_token=session_token,
            manifest_version=current_version,
            is_incremental=is_incremental,
            total_active_articles=len(records),
            download_items=download_items,
            purge_article_ids=purge_ids,
        )

    async def apply_reading_states(
        self,
        session: AsyncSession,
        device: Device,
        req: BatchStateSyncRequest,
    ) -> BatchStateSyncResponse:
        """Batch commit offline reading states with conflict resolution and idempotency."""
        committed = 0
        conflicts = 0
        now = datetime.now(timezone.utc)

        for item in req.states:
            # Foreign key safety guard: if article does not exist in DB (e.g. purged/expired), skip gracefully
            stmt_art_check = select(Article.id).where(Article.id == item.article_id)
            if not (await session.execute(stmt_art_check)).scalar_one_or_none():
                logger.warning("Skipping reading state for non-existent article %d", item.article_id)
                continue

            stmt = select(ReadingState).where(
                ReadingState.device_id == device.id,
                ReadingState.article_id == item.article_id,
            )
            existing = (await session.execute(stmt)).scalar_one_or_none()

            parsed_read_at = None
            if item.last_read_at:
                try:
                    parsed_read_at = datetime.fromisoformat(item.last_read_at)
                except Exception:
                    pass

            if existing is None:
                # First time reporting state for this article
                new_state = ReadingState(
                    device_id=device.id,
                    article_id=item.article_id,
                    state=item.state.value,
                    progress=item.progress,
                    reading_duration_seconds=item.reading_duration_seconds,
                    is_starred=item.is_saved,
                    last_read_at=_ensure_utc(parsed_read_at) or now,
                    synced_at=now,
                )
                session.add(new_state)
                committed += 1
            else:
                # Conflict Arbitration Rules:
                # 1. Star / Saved flag: Keep saved if either side is saved
                if item.is_saved:
                    existing.is_starred = True

                # 2. Reading progress is strictly monotonically increasing
                if item.progress > existing.progress:
                    existing.progress = item.progress
                elif item.progress < existing.progress:
                    conflicts += 1  # Retained higher server progress

                # 3. State hierarchy: READ > IN_PROGRESS > NEW
                state_rank = {
                    ReadingStateEnum.NEW.value: 1,
                    ReadingStateEnum.IN_PROGRESS.value: 2,
                    ReadingStateEnum.READ.value: 3,
                    ReadingStateEnum.DISMISSED.value: 3,
                }
                server_rank = state_rank.get(existing.state, 1)
                client_rank = state_rank.get(item.state.value, 1)

                if client_rank >= server_rank:
                    existing.state = item.state.value
                else:
                    conflicts += 1  # Don't demote READ back to IN_PROGRESS

                # 4. Accumulate reading duration
                existing.reading_duration_seconds += item.reading_duration_seconds

                if parsed_read_at and (not existing.last_read_at or _ensure_utc(parsed_read_at) > _ensure_utc(existing.last_read_at)):
                    existing.last_read_at = _ensure_utc(parsed_read_at)
                existing.synced_at = now
                committed += 1

            # If article is read or dismissed and not saved, remove from active queue
            if item.state in (ReadingStateEnum.READ, ReadingStateEnum.DISMISSED) and not item.is_saved:
                await session.execute(
                    delete(ReadingQueue).where(
                        ReadingQueue.device_id == device.id,
                        ReadingQueue.article_id == item.article_id,
                    )
                )

        await session.commit()
        return BatchStateSyncResponse(
            committed_count=committed,
            failed_count=0,
            conflicts_resolved=conflicts,
        )

    async def complete_sync(
        self,
        session: AsyncSession,
        device: Device,
        req: SyncCompleteRequest,
    ) -> bool:
        """Mark sync session completed and record device's applied version."""
        now = datetime.now(timezone.utc)
        device.current_manifest_version = req.committed_manifest_version
        device.last_seen_at = now

        # Update session record
        stmt = select(SyncSession).where(
            SyncSession.device_id == device.id,
            SyncSession.session_token == req.session_token,
        )
        sync_sess = (await session.execute(stmt)).scalar_one_or_none()
        if sync_sess:
            sync_sess.status = "completed"
            sync_sess.completed_at = now
            sync_sess.items_downloaded = req.downloaded_count

        await session.commit()
        return True

    async def trigger_sync_now(
        self,
        session_factory: async_sessionmaker[AsyncSession],
        fetcher: Any,
        article_service: Any,
        feed_service: Any,
        device: Device,
    ) -> SyncNowResponse:
        """Execute Sync Now pipeline: Fetch -> Extract -> Curate -> New Manifest."""
        logger.info("Executing Sync Now pipeline for device %s...", device.id)

        # 1. Refresh active feeds
        feed_res = await feed_service.refresh_all_active_feeds(session_factory, fetcher)
        new_fetched = feed_res.get("total_new_articles", 0)

        # 2. Extract pending articles
        extract_res = await article_service.batch_process_pending(session_factory, limit=30)
        extracted = extract_res.get("processed", 0)

        # 3. Force rebalance and curate queue
        async with session_factory() as session:
            manifest_dto = await self.queue_service.replenish_queue(session, device.id, force=True)

            q_stmt = (
                select(Article, ReadingQueue)
                .join(ReadingQueue, ReadingQueue.article_id == Article.id)
                .where(ReadingQueue.device_id == device.id)
            )
            records = (await session.execute(q_stmt)).all()

            if self.media_service:
                active_ids = [art.id for art, _ in records]
                assets_map: Dict[int, List[Asset]] = {}
                if active_ids:
                    a_res = await session.execute(select(Asset).where(Asset.article_id.in_(active_ids)))
                    for ast in a_res.scalars().all():
                        assets_map.setdefault(ast.article_id, []).append(ast)
                for art, _ in records:
                    if self._article_needs_media_prep(art.id, assets_map):
                        try:
                            async with self._media_db_lock:
                                await self._ensure_article_and_media(session, art.id)
                        except Exception as me:
                            logger.warning("Sync Now media processing failed for article %d: %s", art.id, me)

            new_version = self.compute_manifest_version([(a, q) for a, q in records])

        return SyncNowResponse(
            status="completed",
            new_articles_fetched=new_fetched,
            articles_extracted=extracted,
            latest_manifest_version=new_version,
            total_queue_minutes=manifest_dto.inventory.total_reading_minutes,
        )

    def _article_has_unprocessed_images(self, article_id: int) -> bool:
        """Check if persisted article JSON still contains remote http(s) ImageBlock src URLs."""
        if not self.media_service:
            return False
        dto = self.media_service.article_storage.read_article_json(article_id)
        if not dto or not dto.content_blocks:
            return False
        for blk in dto.content_blocks:
            src = getattr(blk, "src", None)
            if getattr(blk, "type", None) == "image" and isinstance(src, str) and src.startswith(("http://", "https://")):
                return True
        return False

    def _article_needs_media_prep(self, article_id: int, assets_map: Dict[int, List[Asset]]) -> bool:
        """Check if an article lacks JSON document, lacks assets, or has unprocessed remote images."""
        if not self.media_service:
            return False
        if article_id not in assets_map:
            return True
        dto = self.media_service.article_storage.read_article_json(article_id)
        if dto is None:
            return True
        return self._article_has_unprocessed_images(article_id)

    async def _ensure_article_and_media(self, session: AsyncSession, article_id: int) -> None:
        """Ensure article JSON exists on disk, then run media downloading and dithering."""
        if not self.media_service:
            return
        dto = self.media_service.article_storage.read_article_json(article_id)
        if dto is None and self.article_service is not None:
            await self.article_service.process_article(session, article_id)
        await self.media_service.process_article_media(session, article_id)

    async def _run_background_media_batch(self, article_ids: List[int]) -> None:
        """Process a batch of articles sequentially in a single background task."""
        for aid in article_ids:
            await self._safe_background_media_process(aid)

    async def prepare_active_queue_media(
        self,
        session_factory: async_sessionmaker[AsyncSession],
        device_id: Optional[int] = None,
    ) -> Dict[str, int]:
        """Backfill missing JSON and unprocessed images for all active reading queue items."""
        if not self.media_service:
            return {"candidates": 0, "processed": 0, "failed": 0}

        async with session_factory() as session:
            q_stmt = select(ReadingQueue.article_id).where(ReadingQueue.sync_status != "removed")
            if device_id is not None:
                q_stmt = q_stmt.where(ReadingQueue.device_id == device_id)
            q_stmt = q_stmt.order_by(ReadingQueue.priority.desc())
            active_ids = list(dict.fromkeys((await session.execute(q_stmt)).scalars().all()))

            assets_map: Dict[int, List[Asset]] = {}
            if active_ids:
                a_res = await session.execute(select(Asset).where(Asset.article_id.in_(active_ids)))
                for ast in a_res.scalars().all():
                    assets_map.setdefault(ast.article_id, []).append(ast)

            candidates = [aid for aid in active_ids if self._article_needs_media_prep(aid, assets_map)]

        processed = 0
        failed = 0
        for aid in candidates:
            try:
                async with self._media_db_lock:
                    async with session_factory() as session:
                        await self._ensure_article_and_media(session, aid)
                processed += 1
            except Exception as e:
                logger.warning("Active queue media prep failed for article %d: %s", aid, e)
                failed += 1

        return {"candidates": len(candidates), "processed": processed, "failed": failed}

    async def _safe_background_media_process(self, article_id: int) -> None:
        """Background non-blocking article extraction & media downloader/converter (SQLite-serialized)."""
        if not self.media_service or not self.session_factory:
            self._pending_media_ids.discard(article_id)
            return
        try:
            async with self._media_db_lock:
                async with self.session_factory() as session:
                    await self._ensure_article_and_media(session, article_id)
        except Exception as e:
            logger.warning("Background media processing failed for article %d: %s", article_id, e, exc_info=True)
        finally:
            self._pending_media_ids.discard(article_id)
