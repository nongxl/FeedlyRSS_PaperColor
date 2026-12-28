"""Article Content and Normalization REST Endpoints."""

from __future__ import annotations

from typing import Any, Dict
from fastapi import APIRouter, Depends, Query, Request
from sqlalchemy.ext.asyncio import AsyncSession

from app.models.article_blocks import NormalizedArticleDTO
from app.services.article_service import ArticleService

router = APIRouter(prefix="/articles", tags=["Articles"])


async def get_session(request: Request):
    """Dependency helper yielding DB session from app state."""
    db_manager = request.app.state.db_manager
    async with db_manager.session_factory() as session:
        yield session


def get_article_service(request: Request) -> ArticleService:
    return request.app.state.article_service


@router.get("/{article_id}", response_model=NormalizedArticleDTO)
async def get_article_endpoint(
    article_id: int,
    session: AsyncSession = Depends(get_session),
    service: ArticleService = Depends(get_article_service),
):
    """Get fully normalized article document with structured content blocks."""
    art = await service.get_article(session, article_id)
    # Strip heavy redundant raw HTML summary for client if content blocks are available
    if art and art.content_blocks:
        art = art.model_copy(update={"summary": None})
    return art


@router.post("/{article_id}/extract", response_model=NormalizedArticleDTO)
async def extract_article_endpoint(
    article_id: int,
    force: bool = Query(True, description="Force re-extraction even if already processed"),
    session: AsyncSession = Depends(get_session),
    service: ArticleService = Depends(get_article_service),
):
    """Manually trigger extraction and block conversion for an article."""
    return await service.process_article(session, article_id, force=force)


@router.post("/extract-pending")
async def extract_pending_endpoint(
    limit: int = Query(20, ge=1, le=100),
    request: Request = None,  # type: ignore
    service: ArticleService = Depends(get_article_service),
):
    """Batch process pending articles awaiting full-text extraction."""
    db_manager = request.app.state.db_manager
    return await service.batch_process_pending(db_manager.session_factory, limit=limit)

