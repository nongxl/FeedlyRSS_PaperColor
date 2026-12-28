"""Article Disk Persistence and JSON Document Management."""

from __future__ import annotations

import hashlib
import json
import logging
from pathlib import Path
from typing import Optional
from sqlalchemy import select
from sqlalchemy.ext.asyncio import AsyncSession

from app.core.config import AppConfig
from app.models.article_blocks import NormalizedArticleDTO
from app.models.entities import Article, ArticleContent

logger = logging.getLogger("paperfeed.article_storage")


class ArticleStorage:
    """Manages independent article JSON file storage and metadata linkage."""

    def __init__(self, config: AppConfig):
        self.config = config
        self.articles_dir = Path(config.storage.articles_dir)
        self.articles_dir.mkdir(parents=True, exist_ok=True)

    def get_article_file_path(self, article_id: int) -> Path:
        """Return standardized disk path for an article JSON document."""
        return self.articles_dir / f"{article_id}.json"

    def write_article_json(self, article_dto: NormalizedArticleDTO) -> Path:
        """Persist normalized article JSON document to disk and return path."""
        file_path = self.get_article_file_path(article_dto.id)
        payload = article_dto.model_dump_json(indent=2)

        # Atomic file write using temporary file
        tmp_path = file_path.with_suffix(".tmp")
        tmp_path.write_text(payload, encoding="utf-8")
        tmp_path.replace(file_path)

        return file_path

    def read_article_json(self, article_id: int) -> Optional[NormalizedArticleDTO]:
        """Load article directly from disk JSON without database dependency."""
        file_path = self.get_article_file_path(article_id)
        if not file_path.exists():
            return None
        try:
            content = file_path.read_text(encoding="utf-8")
            return NormalizedArticleDTO.model_validate_json(content)
        except Exception as e:
            logger.error("Failed to read article JSON %s: %s", file_path, e)
            return None

    async def sync_to_database(
        self,
        session: AsyncSession,
        article: Article,
        article_dto: NormalizedArticleDTO,
        file_path: Path,
    ) -> None:
        """Update Article metadata and link ArticleContent record."""
        # 1. Update article core attributes
        article.word_count = article_dto.word_count
        article.estimated_reading_minutes = article_dto.estimated_reading_minutes
        article.content_hash = article_dto.checksum
        article.status = "processed" if article_dto.content_status in ("FULL", "SUMMARY") else "error"
        if article_dto.summary:
            article.summary = article_dto.summary

        # 2. Check or create ArticleContent
        stmt = select(ArticleContent).where(ArticleContent.article_id == article.id)
        result = await session.execute(stmt)
        content_record = result.scalar_one_or_none()

        byte_size = file_path.stat().st_size
        try:
            relative_path = str(file_path.relative_to(Path(".").resolve())).replace("\\", "/")
        except ValueError:
            relative_path = str(file_path).replace("\\", "/")

        if content_record is None:
            content_record = ArticleContent(
                article_id=article.id,
                file_path=relative_path,
                byte_size=byte_size,
                content_format="json_blocks",
                summary=article_dto.summary,
            )
            session.add(content_record)
        else:
            content_record.file_path = relative_path
            content_record.byte_size = byte_size
            content_record.content_format = "json_blocks"
            content_record.summary = article_dto.summary

        await session.commit()
