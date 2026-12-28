"""Integration tests for SQLite async database engine and persistence."""

import os
from pathlib import Path
import pytest
from sqlalchemy import select
from app.core.config import AppConfig
from app.core.database import DatabaseManager
from app.models.entities import Feed, Article


@pytest.mark.asyncio
async def test_database_initialization_and_persistence(tmp_path: Path):
    """Verify database tables are created and data persists across connection restarts."""
    db_file = tmp_path / "test_paperfeed.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)

    # 1. Initialize DB and create a Feed record
    db_manager = DatabaseManager(config)
    await db_manager.init_db()

    assert await db_manager.check_health() is True

    async with db_manager.session_factory() as session:
        feed = Feed(
            url="https://example.com/rss.xml",
            title="Example Feed",
            site_url="https://example.com",
            proxy_policy="default",
        )
        session.add(feed)
        await session.commit()
        feed_id = feed.id
        assert feed_id is not None

    # Close engine pool (simulating shutdown)
    await db_manager.close()

    # 2. Re-open database with a new manager instance and verify record persistence
    db_manager2 = DatabaseManager(config)
    async with db_manager2.session_factory() as session2:
        stmt = select(Feed).where(Feed.id == feed_id)
        result = await session2.execute(stmt)
        persisted_feed = result.scalar_one_or_none()

        assert persisted_feed is not None
        assert persisted_feed.url == "https://example.com/rss.xml"
        assert persisted_feed.title == "Example Feed"

    await db_manager2.close()

