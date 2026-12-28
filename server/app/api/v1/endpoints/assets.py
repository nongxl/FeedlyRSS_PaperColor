"""Media Asset Serving and Article Media Processing Endpoints."""

from __future__ import annotations

from pathlib import Path
from fastapi import APIRouter, Depends, HTTPException, Request, Response
from fastapi.responses import FileResponse
from sqlalchemy.ext.asyncio import AsyncSession

from app.models.entities import Asset
from app.services.media_service import MediaService

router = APIRouter(prefix="/assets", tags=["Media Assets"])


async def get_session(request: Request):
    """Dependency helper yielding DB session from app state."""
    db_manager = request.app.state.db_manager
    async with db_manager.session_factory() as session:
        yield session


def get_media_service(request: Request) -> MediaService:
    return request.app.state.media_service


@router.get("/{asset_id}")
async def get_asset_file_endpoint(
    asset_id: int,
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Stream dithered Spectra 6 image asset with ETag and SHA-256 validation."""
    asset = await session.get(Asset, asset_id)
    if not asset:
        raise HTTPException(status_code=404, detail="Asset not found")

    cfg = request.app.state.config
    allowed_dir = Path(cfg.storage.media_dir).resolve()

    file_path = Path(asset.local_path).resolve()
    if not file_path.exists():
        candidate = (allowed_dir / Path(asset.local_path).name).resolve()
        if candidate.exists():
            file_path = candidate
        else:
            raise HTTPException(status_code=404, detail="Asset file missing on disk")

    # Path traversal protection
    try:
        file_path.relative_to(allowed_dir)
    except ValueError:
        raise HTTPException(status_code=403, detail="Access to path forbidden.")

    # If-None-Match ETag check
    etag = f'"{asset.sha256}"'
    if request.headers.get("if-none-match") == etag:
        return Response(status_code=304)

    return FileResponse(
        path=file_path,
        media_type=asset.mime_type or "image/png",
        headers={
            "ETag": etag,
            "X-Checksum-SHA256": asset.sha256,
            "Cache-Control": "public, max-age=31536000, immutable",
        },
    )


@router.post("/process-article/{article_id}")
async def process_article_media_endpoint(
    article_id: int,
    session: AsyncSession = Depends(get_session),
    media_service: MediaService = Depends(get_media_service),
):
    """Trigger media asset downloads, Spectra 6 dithering, and QR generation for an article."""
    try:
        updated_dto = await media_service.process_article_media(session, article_id)
        return updated_dto
    except ValueError as e:
        raise HTTPException(status_code=400, detail=str(e))

