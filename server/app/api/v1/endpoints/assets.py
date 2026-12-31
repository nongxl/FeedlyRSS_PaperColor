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


def _sniff_image_mime(data: bytes) -> str:
    if data.startswith(b"\x89PNG\r\n\x1a\n"):
        return "image/png"
    if data.startswith(b"\xff\xd8\xff"):
        return "image/jpeg"
    if data.startswith(b"GIF87a") or data.startswith(b"GIF89a"):
        return "image/gif"
    if len(data) >= 12 and data[:4] == b"RIFF" and data[8:12] == b"WEBP":
        return "image/webp"
    return "image/jpeg"


@router.get("/{asset_id}/original")
async def get_asset_original_endpoint(
    asset_id: int,
    request: Request,
    session: AsyncSession = Depends(get_session),
    media_service: MediaService = Depends(get_media_service),
):
    """Proxy original remote image bytes (with proper Referer & proxy), falling back to local dithered PNG."""
    asset = await session.get(Asset, asset_id)
    if not asset:
        raise HTTPException(status_code=404, detail="Asset not found")

    if (
        asset.asset_type != "qr_code"
        and asset.original_url
        and asset.original_url.startswith(("http://", "https://"))
    ):
        raw_bytes = await media_service.download_image_bytes(asset.original_url)
        if raw_bytes:
            return Response(
                content=raw_bytes,
                media_type=_sniff_image_mime(raw_bytes),
                headers={"Cache-Control": "public, max-age=86400"},
            )

    return await get_asset_file_endpoint(asset_id=asset_id, request=request, session=session)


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

