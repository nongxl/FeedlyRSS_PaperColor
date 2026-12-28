"""Reading Queue and Reading State REST Endpoints."""

from __future__ import annotations

from typing import Optional
from fastapi import APIRouter, Depends, Query, Request
from sqlalchemy.ext.asyncio import AsyncSession

from app.models.queue_dto import (
    InventorySummaryDTO,
    QueueManifestDTO,
    UpdateArticleStateRequest,
)
from app.services.queue_service import QueueService

router = APIRouter(prefix="/queue", tags=["Reading Queue"])


async def get_session(request: Request):
    """Dependency helper yielding DB session from app state."""
    db_manager = request.app.state.db_manager
    async with db_manager.session_factory() as session:
        yield session


def get_queue_service(request: Request) -> QueueService:
    return request.app.state.queue_service


@router.get("", response_model=QueueManifestDTO)
async def get_queue_manifest_endpoint(
    device_id: Optional[int] = Query(None, description="Optional target device ID"),
    auto_replenish: bool = Query(True, description="Automatically replenish if inventory is low"),
    session: AsyncSession = Depends(get_session),
    service: QueueService = Depends(get_queue_service),
):
    """Get active reading queue manifest for device with automatic replenishment check."""
    if auto_replenish:
        return await service.replenish_queue(session, device_id=device_id, force=False)
    return await service.get_queue_manifest(session, device_id=device_id)


@router.get("/inventory", response_model=InventorySummaryDTO)
async def get_queue_inventory_endpoint(
    device_id: Optional[int] = Query(None, description="Optional target device ID"),
    session: AsyncSession = Depends(get_session),
    service: QueueService = Depends(get_queue_service),
):
    """Get inventory status and reading time summary."""
    return await service.calculate_inventory(session, device_id=device_id)


@router.post("/replenish", response_model=QueueManifestDTO)
async def replenish_queue_endpoint(
    device_id: Optional[int] = Query(None, description="Optional target device ID"),
    session: AsyncSession = Depends(get_session),
    service: QueueService = Depends(get_queue_service),
):
    """Trigger replenishment if reading time is below threshold."""
    return await service.replenish_queue(session, device_id=device_id, force=False)


@router.post("/rebalance", response_model=QueueManifestDTO)
async def rebalance_queue_endpoint(
    device_id: Optional[int] = Query(None, description="Optional target device ID"),
    session: AsyncSession = Depends(get_session),
    service: QueueService = Depends(get_queue_service),
):
    """Force re-curate and rebalance the entire queue from scratch."""
    return await service.replenish_queue(session, device_id=device_id, force=True)


@router.post("/items/{article_id}/state")
async def update_article_state_endpoint(
    article_id: int,
    req: UpdateArticleStateRequest,
    device_id: Optional[int] = Query(None, description="Optional target device ID"),
    session: AsyncSession = Depends(get_session),
    service: QueueService = Depends(get_queue_service),
):
    """Update article reading state and decouple bookmark / star status."""
    rec = await service.update_article_reading_state(
        session=session,
        article_id=article_id,
        req=req,
        device_id=device_id,
    )
    return {
        "article_id": rec.article_id,
        "state": rec.state,
        "progress": rec.progress,
        "is_saved": rec.is_starred,
        "last_read_at": rec.last_read_at.isoformat() if rec.last_read_at else None,
    }

