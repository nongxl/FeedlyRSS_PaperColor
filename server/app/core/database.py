"""SQLAlchemy 2.0 Async Database Connection and Session Management."""

from __future__ import annotations

import logging
from pathlib import Path
from typing import AsyncGenerator
from sqlalchemy import text
from sqlalchemy.ext.asyncio import (
    AsyncEngine,
    AsyncSession,
    async_sessionmaker,
    create_async_engine,
)
from app.core.config import AppConfig
from app.models.base import Base

logger = logging.getLogger("paperfeed.database")


class DatabaseManager:
    """Manages SQLite async engine, session makers, and schema lifecycle."""

    def __init__(self, config: AppConfig):
        self.config = config
        self.db_path = Path(config.storage.database_path)
        # Ensure parent directory exists
        self.db_path.parent.mkdir(parents=True, exist_ok=True)

        # Formulate SQLite async connection URI
        # Handle Windows paths by normalizing slashes
        clean_path = str(self.db_path.resolve()).replace("\\", "/")
        self.database_url = f"sqlite+aiosqlite:///{clean_path}"

        self.engine: AsyncEngine = create_async_engine(
            self.database_url,
            echo=(config.server.log_level.upper() == "DEBUG"),
            future=True,
        )

        self.session_factory = async_sessionmaker(
            bind=self.engine,
            class_=AsyncSession,
            expire_on_commit=False,
            autoflush=False,
        )

    async def init_db(self) -> None:
        """Initialize database pragmas (WAL + foreign keys) and create tables."""
        async with self.engine.begin() as conn:
            # Enable SQLite WAL mode and foreign keys for durability and concurrency
            await conn.execute(text("PRAGMA journal_mode = WAL;"))
            await conn.execute(text("PRAGMA foreign_keys = ON;"))
            # Create tables from models
            await conn.run_sync(Base.metadata.create_all)
        logger.info("Database schema initialized successfully at %s", self.db_path)

    async def get_session(self) -> AsyncGenerator[AsyncSession, None]:
        """Dependency for FastAPI endpoints providing scoped DB sessions."""
        async with self.session_factory() as session:
            try:
                yield session
                await session.commit()
            except Exception:
                await session.rollback()
                raise
            finally:
                await session.close()

    async def check_health(self) -> bool:
        """Verify database connectivity and query execution."""
        try:
            async with self.engine.connect() as conn:
                result = await conn.execute(text("SELECT 1"))
                row = result.scalar()
                return row == 1
        except Exception as e:
            logger.error("Database health check failed: %s", e)
            return False

    async def close(self) -> None:
        """Dispose of the database engine pool."""
        await self.engine.dispose()
        logger.info("Database connection pool closed.")

