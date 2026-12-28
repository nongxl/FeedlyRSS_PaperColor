"""Device Synchronization and Pairing REST Endpoints."""

from __future__ import annotations

from typing import Optional
from fastapi import APIRouter, Depends, Header, HTTPException, Query, Request
from sqlalchemy.ext.asyncio import AsyncSession

from app.api.auth import get_authenticated_device
from app.models.entities import Device
from app.models.sync_dto import (
    BatchStateSyncRequest,
    BatchStateSyncResponse,
    BootstrapResponse,
    DevicePairRequest,
    DevicePairResponse,
    DeviceRevokeRequest,
    IncrementalManifestResponse,
    SyncCompleteRequest,
    SyncNowResponse,
)
from app.services.sync_service import SyncService

router = APIRouter(tags=["Device Sync & Protocol"])


async def get_session(request: Request):
    """Dependency helper yielding DB session from app state."""
    db_manager = request.app.state.db_manager
    async with db_manager.session_factory() as session:
        yield session


def get_sync_service(request: Request) -> SyncService:
    return request.app.state.sync_service


@router.post("/device/pair", response_model=DevicePairResponse)
async def pair_device_endpoint(
    req: DevicePairRequest,
    session: AsyncSession = Depends(get_session),
    sync_service: SyncService = Depends(get_sync_service),
):
    """Pair a new or existing PaperColor device."""
    return await sync_service.pair_device(session, req)


@router.post("/device/revoke")
async def revoke_device_endpoint(
    req: DeviceRevokeRequest,
    session: AsyncSession = Depends(get_session),
    sync_service: SyncService = Depends(get_sync_service),
):
    """Revoke device access token immediately."""
    success = await sync_service.revoke_device(session, device_id=req.device_id, device_uid=req.device_uid)
    if not success:
        raise HTTPException(status_code=404, detail="Device not found.")
    return {"status": "revoked"}


@router.get("/device/bootstrap", response_model=BootstrapResponse)
@router.post("/device/bootstrap", response_model=BootstrapResponse)
async def bootstrap_device_endpoint(
    client_version: Optional[str] = Query(None, description="Current manifest hash on device SD card"),
    device: Device = Depends(get_authenticated_device),
    session: AsyncSession = Depends(get_session),
    sync_service: SyncService = Depends(get_sync_service),
):
    """Device handshake and bootstrap configuration query."""
    return await sync_service.bootstrap_device(session, device, client_version)


@router.get("/device/manifest", response_model=IncrementalManifestResponse)
async def get_device_manifest_endpoint(
    session_token: str = Query(..., description="Active sync session token from bootstrap"),
    since_version: Optional[str] = Query(None, description="Previous manifest version applied on device"),
    device: Device = Depends(get_authenticated_device),
    session: AsyncSession = Depends(get_session),
    sync_service: SyncService = Depends(get_sync_service),
):
    """Fetch incremental manifest diff for the current session."""
    return await sync_service.get_incremental_manifest(session, device, session_token, since_version)


@router.post("/device/reading-state/batch", response_model=BatchStateSyncResponse)
async def batch_reading_state_endpoint(
    req: BatchStateSyncRequest,
    device: Device = Depends(get_authenticated_device),
    session: AsyncSession = Depends(get_session),
    sync_service: SyncService = Depends(get_sync_service),
):
    """Batch commit offline reading states with conflict resolution."""
    return await sync_service.apply_reading_states(session, device, req)


@router.post("/device/sync/complete")
async def sync_complete_endpoint(
    req: SyncCompleteRequest,
    device: Device = Depends(get_authenticated_device),
    session: AsyncSession = Depends(get_session),
    sync_service: SyncService = Depends(get_sync_service),
):
    """Confirm sync session completion and persist applied version hash."""
    success = await sync_service.complete_sync(session, device, req)
    return {"status": "completed" if success else "failed"}


@router.post("/sync/now", response_model=SyncNowResponse)
async def sync_now_endpoint(
    request: Request,
    device: Device = Depends(get_authenticated_device),
    sync_service: SyncService = Depends(get_sync_service),
):
    """Manually trigger immediate full pipeline execution: fetch, extract, curate."""
    db_manager = request.app.state.db_manager
    fetcher = request.app.state.fetcher
    article_service = request.app.state.article_service
    from app.services.feed_service import FeedService
    return await sync_service.trigger_sync_now(
        session_factory=db_manager.session_factory,
        fetcher=fetcher,
        article_service=article_service,
        feed_service=FeedService,
        device=device,
    )
