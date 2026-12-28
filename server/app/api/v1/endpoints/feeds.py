"""Feed Management and Ingestion Endpoints."""

from __future__ import annotations

from typing import Any, Dict, List, Optional
from fastapi import APIRouter, Depends, File, HTTPException, Query, Request, Response, UploadFile
from pydantic import BaseModel, HttpUrl
from sqlalchemy.ext.asyncio import AsyncSession

from app.adapters.opml import parse_opml
from app.services.feed_service import FeedService

router = APIRouter(prefix="/feeds", tags=["Feeds"])


class FeedCreateRequest(BaseModel):
    url: str
    title: str
    site_url: Optional[str] = None
    description: Optional[str] = None
    category: Optional[str] = None
    proxy_policy: str = "default"
    custom_proxy_url: Optional[str] = None
    is_active: bool = True


class FeedUpdateRequest(BaseModel):
    title: Optional[str] = None
    category: Optional[str] = None
    is_active: Optional[bool] = None
    proxy_policy: Optional[str] = None
    custom_proxy_url: Optional[str] = None


class FeedResponse(BaseModel):
    id: int
    url: str
    title: str
    site_url: Optional[str] = None
    description: Optional[str] = None
    category: Optional[str] = None
    is_active: bool
    proxy_policy: str
    custom_proxy_url: Optional[str] = None
    fetch_status: str
    failure_count: int
    last_error: Optional[str] = None
    last_fetched_at: Optional[str] = None

    @classmethod
    def from_orm(cls, feed) -> FeedResponse:
        return cls(
            id=feed.id,
            url=feed.url,
            title=feed.title,
            site_url=feed.site_url,
            description=feed.description,
            category=feed.category,
            is_active=feed.is_active,
            proxy_policy=feed.proxy_policy,
            custom_proxy_url=feed.custom_proxy_url,
            fetch_status=feed.fetch_status,
            failure_count=feed.failure_count,
            last_error=feed.last_error,
            last_fetched_at=feed.last_fetched_at.isoformat() if feed.last_fetched_at else None,
        )


async def get_session(request: Request):
    """Dependency helper yielding DB session from app state."""
    db_manager = request.app.state.db_manager
    async with db_manager.session_factory() as session:
        yield session


@router.get("", response_model=List[FeedResponse])
async def list_feeds(
    category: Optional[str] = Query(None, description="Filter feeds by category"),
    is_active: Optional[bool] = Query(None, description="Filter feeds by active status"),
    session: AsyncSession = Depends(get_session),
):
    """List feeds with optional category and active filtering."""
    feeds = await FeedService.list_feeds(session, category=category, is_active=is_active)
    return [FeedResponse.from_orm(f) for f in feeds]


@router.post("", response_model=FeedResponse, status_code=201)
async def create_feed(
    req: FeedCreateRequest,
    session: AsyncSession = Depends(get_session),
):
    """Create a new feed."""
    try:
        feed = await FeedService.create_feed(
            session=session,
            url=req.url,
            title=req.title,
            site_url=req.site_url,
            description=req.description,
            category=req.category,
            proxy_policy=req.proxy_policy,
            custom_proxy_url=req.custom_proxy_url,
            is_active=req.is_active,
        )
        return FeedResponse.from_orm(feed)
    except ValueError as e:
        raise HTTPException(status_code=400, detail=str(e))


@router.get("/{feed_id}", response_model=FeedResponse)
async def get_feed(
    feed_id: int,
    session: AsyncSession = Depends(get_session),
):
    """Get single feed details."""
    feed = await FeedService.get_feed(session, feed_id)
    return FeedResponse.from_orm(feed)


@router.put("/{feed_id}", response_model=FeedResponse)
async def update_feed(
    feed_id: int,
    req: FeedUpdateRequest,
    session: AsyncSession = Depends(get_session),
):
    """Update feed metadata and settings."""
    feed = await FeedService.update_feed(
        session=session,
        feed_id=feed_id,
        title=req.title,
        category=req.category,
        is_active=req.is_active,
        proxy_policy=req.proxy_policy,
        custom_proxy_url=req.custom_proxy_url,
    )
    return FeedResponse.from_orm(feed)


@router.delete("/{feed_id}", status_code=204)
async def delete_feed(
    feed_id: int,
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Delete a feed and all associated articles."""
    cleanup_service = getattr(request.app.state, "cleanup_service", None)
    await FeedService.delete_feed(session, feed_id, cleanup_service=cleanup_service)
    return Response(status_code=204)


@router.post("/import/opml")
async def import_opml_endpoint(
    file: UploadFile = File(...),
    session: AsyncSession = Depends(get_session),
):
    """Upload and import feeds from an OPML file."""
    content = await file.read()
    opml_result = parse_opml(content)
    result = await FeedService.import_opml(session, opml_result)
    return result


@router.get("/export/opml")
async def export_opml_endpoint(
    session: AsyncSession = Depends(get_session),
):
    """Export all registered feeds as an OPML 2.0 XML file."""
    opml_xml = await FeedService.export_opml_string(session)
    return Response(
        content=opml_xml,
        media_type="application/xml",
        headers={"Content-Disposition": 'attachment; filename="paperfeed-subscriptions.opml"'},
    )


@router.post("/{feed_id}/refresh")
async def refresh_single_feed_endpoint(
    feed_id: int,
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Trigger immediate refresh for a single feed."""
    fetcher = request.app.state.fetcher
    result = await FeedService.refresh_single_feed(session, feed_id, fetcher)
    return result


@router.post("/refresh-all")
async def refresh_all_feeds_endpoint(
    request: Request,
):
    """Trigger immediate refresh for all active feeds."""
    fetcher = request.app.state.fetcher
    db_manager = request.app.state.db_manager
    config = request.app.state.config
    result = await FeedService.refresh_all_active_feeds(
        session_factory=db_manager.session_factory,
        fetcher=fetcher,
        max_concurrent=config.feed_engine.max_concurrent_fetches,
    )
    return result

