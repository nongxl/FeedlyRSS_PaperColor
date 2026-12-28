"""Reading Queue Business Management Service."""

from __future__ import annotations

import logging
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional, Set
from sqlalchemy import delete, select
from sqlalchemy.ext.asyncio import AsyncSession

from app.core.config import AppConfig
from app.models.entities import Article, Device, Feed, ReadingQueue, ReadingState
from app.models.queue_dto import (
    ContentPoolEnum,
    InventorySummaryDTO,
    QueueItemDTO,
    QueueManifestDTO,
    ReadingStateEnum,
    UpdateArticleStateRequest,
)
from app.services.queue_scheduler import QueueScheduler

logger = logging.getLogger("paperfeed.queue_service")


class QueueService:
    """Service handling reading queue inventory, scheduling, and reading states."""

    def __init__(self, config: AppConfig, scheduler: QueueScheduler):
        self.config = config
        self.scheduler = scheduler

    async def get_or_create_default_device(self, session: AsyncSession) -> Device:
        """Ensure at least one default device exists for standalone server operation."""
        stmt = select(Device).order_by(Device.id.asc()).limit(1)
        device = (await session.execute(stmt)).scalar_one_or_none()
        if device:
            return device

        device = Device(
            device_uid="default_papercolor_device",
            name="Default PaperColor Device",
            auth_token=self.config.device.device_token,
            firmware_version="v0.1.0",
        )
        session.add(device)
        await session.commit()
        await session.refresh(device)
        return device

    async def resolve_device(self, session: AsyncSession, device_id: Optional[int] = None) -> Device:
        """Resolve specific device or fallback to default device."""
        if device_id:
            dev = await session.get(Device, device_id)
            if dev:
                return dev
        return await self.get_or_create_default_device(session)

    async def calculate_inventory(
        self,
        session: AsyncSession,
        device_id: Optional[int] = None,
    ) -> InventorySummaryDTO:
        """Calculate reading time inventory and breakdown for device's active queue."""
        device = await self.resolve_device(session, device_id)

        stmt = (
            select(ReadingQueue, Article)
            .join(Article, ReadingQueue.article_id == Article.id)
            .where(
                ReadingQueue.device_id == device.id,
                ReadingQueue.sync_status != "removed",
            )
        )
        rows = (await session.execute(stmt)).all()

        total_minutes = 0
        fresh_count = 0
        fresh_minutes = 0
        backlog_count = 0
        backlog_minutes = 0

        for queue_item, article in rows:
            mins = max(1, article.estimated_reading_minutes)
            total_minutes += mins
            if queue_item.queue_type == "fresh":
                fresh_count += 1
                fresh_minutes += mins
            else:
                backlog_count += 1
                backlog_minutes += mins

        target = self.config.reading_queue.target_inventory_minutes
        threshold = self.config.reading_queue.low_inventory_threshold_minutes
        is_low = total_minutes < threshold

        if total_minutes >= target:
            status = "sufficient"
        elif total_minutes >= threshold:
            status = "sufficient"
        elif total_minutes > 0:
            status = "low_replenished"
        else:
            status = "depleted"

        return InventorySummaryDTO(
            total_reading_minutes=total_minutes,
            target_minutes=target,
            total_articles=len(rows),
            fresh_count=fresh_count,
            fresh_minutes=fresh_minutes,
            backlog_count=backlog_count,
            backlog_minutes=backlog_minutes,
            is_low_inventory=is_low,
            status=status,
        )

    async def get_queue_manifest(
        self,
        session: AsyncSession,
        device_id: Optional[int] = None,
    ) -> QueueManifestDTO:
        """Retrieve curated queue items, reading state, and inventory summary."""
        device = await self.resolve_device(session, device_id)
        inventory = await self.calculate_inventory(session, device.id)

        stmt = (
            select(ReadingQueue, Article, Feed)
            .join(Article, ReadingQueue.article_id == Article.id)
            .join(Feed, Article.feed_id == Feed.id)
            .where(
                ReadingQueue.device_id == device.id,
                ReadingQueue.sync_status != "removed",
            )
            .order_by(ReadingQueue.priority.desc(), ReadingQueue.queued_at.desc())
        )
        rows = (await session.execute(stmt)).all()

        article_ids = [art.id for _, art, _ in rows]
        states_stmt = select(ReadingState).where(
            ReadingState.device_id == device.id,
            ReadingState.article_id.in_(article_ids),
        )
        states = {s.article_id: s for s in (await session.execute(states_stmt)).scalars().all()}

        items: List[QueueItemDTO] = []
        for q_item, article, feed in rows:
            st = states.get(article.id)
            items.append(
                QueueItemDTO(
                    article_id=article.id,
                    title=article.title,
                    feed_title=feed.title,
                    feed_id=feed.id,
                    category=feed.category,
                    author=article.author,
                    published_at=article.published_at,
                    queue_type=q_item.queue_type,  # type: ignore
                    estimated_reading_minutes=max(1, article.estimated_reading_minutes),
                    priority=q_item.priority,
                    reading_state=st.state if st else "NEW",
                    progress=st.progress if st else 0.0,
                    is_saved=st.is_starred if st else False,
                    summary=article.summary,
                )
            )

        return QueueManifestDTO(
            device_id=device.id,
            inventory=inventory,
            items=items,
        )

    async def replenish_queue(
        self,
        session: AsyncSession,
        device_id: Optional[int] = None,
        force: bool = False,
    ) -> QueueManifestDTO:
        """Replenish reading queue to meet target inventory reading minutes."""
        device = await self.resolve_device(session, device_id)
        inventory = await self.calculate_inventory(session, device.id)

        # Check if replenishment is needed
        if not force and not inventory.is_low_inventory:
            return await self.get_queue_manifest(session, device.id)

        logger.info(
            "Replenishing queue for device %s (current: %s mins, target: %s mins)",
            device.id,
            inventory.total_reading_minutes,
            self.config.reading_queue.target_inventory_minutes,
        )

        # Gather all candidate articles with feeds and existing reading states
        stmt = (
            select(Article, Feed, ReadingState)
            .join(Feed, Article.feed_id == Feed.id)
            .outerjoin(
                ReadingState,
                (ReadingState.article_id == Article.id) & (ReadingState.device_id == device.id),
            )
            .where(
                Feed.is_active == True,  # noqa: E712
                Article.status != "purged",
            )
            .order_by(Article.published_at.desc())
        )
        all_candidates = (await session.execute(stmt)).all()

        # Query all existing queue records for this device
        existing_stmt = select(ReadingQueue).where(ReadingQueue.device_id == device.id)
        existing_map = {r.article_id: r for r in (await session.execute(existing_stmt)).scalars().all()}
        current_queued_ids = {art_id for art_id, r in existing_map.items() if r.sync_status != "removed"}

        if force:
            # Clear existing queue if force rebalancing
            await session.execute(delete(ReadingQueue).where(ReadingQueue.device_id == device.id))
            existing_map.clear()
            current_queued_ids.clear()

        # Run selection algorithm
        curated = self.scheduler.curate_queue(
            candidates=all_candidates,
            current_queued_article_ids=current_queued_ids,
        )

        now = datetime.now(timezone.utc)
        for article, pool, score in curated:
            if article.id in current_queued_ids:
                continue

            if article.id in existing_map:
                # Reactivate previously removed record without violating unique constraint
                q_item = existing_map[article.id]
                q_item.sync_status = "queued"
                q_item.priority = score
                q_item.queue_type = pool.value
                q_item.queued_at = now
            else:
                q_item = ReadingQueue(
                    device_id=device.id,
                    article_id=article.id,
                    queue_type=pool.value,
                    priority=score,
                    sync_status="queued",
                    queued_at=now,
                )
                session.add(q_item)

        await session.commit()
        return await self.get_queue_manifest(session, device.id)

    async def update_article_reading_state(
        self,
        session: AsyncSession,
        article_id: int,
        req: UpdateArticleStateRequest,
        device_id: Optional[int] = None,
    ) -> ReadingState:
        """Update article reading state and decoupling star/saved status."""
        device = await self.resolve_device(session, device_id)

        stmt = select(ReadingState).where(
            ReadingState.device_id == device.id,
            ReadingState.article_id == article_id,
        )
        state_record = (await session.execute(stmt)).scalar_one_or_none()

        now = datetime.now(timezone.utc)
        if state_record is None:
            state_record = ReadingState(
                device_id=device.id,
                article_id=article_id,
                state=req.state.value,
                progress=req.progress if req.progress is not None else (1.0 if req.state == ReadingStateEnum.READ else 0.0),
                reading_duration_seconds=req.reading_duration_seconds or 0,
                is_starred=req.is_saved if req.is_saved is not None else False,
                last_read_at=now,
                synced_at=now,
            )
            session.add(state_record)
        else:
            state_record.state = req.state.value
            if req.progress is not None:
                state_record.progress = req.progress
            elif req.state == ReadingStateEnum.READ:
                state_record.progress = 1.0

            if req.reading_duration_seconds is not None:
                state_record.reading_duration_seconds += req.reading_duration_seconds

            if req.is_saved is not None:
                # Keep saved state decoupled from read status
                state_record.is_starred = req.is_saved

            state_record.last_read_at = now
            state_record.synced_at = now

        # If article is read or dismissed and not saved, mark queue item as removed
        if req.state in (ReadingStateEnum.READ, ReadingStateEnum.DISMISSED) and not state_record.is_starred:
            await session.execute(
                delete(ReadingQueue).where(
                    ReadingQueue.device_id == device.id,
                    ReadingQueue.article_id == article_id,
                )
            )

        await session.commit()
        await session.refresh(state_record)

        # Trigger automatic replenishment check
        inv = await self.calculate_inventory(session, device.id)
        if inv.is_low_inventory:
            await self.replenish_queue(session, device.id, force=False)

        return state_record

