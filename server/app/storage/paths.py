"""Storage Directory Management & Health Verification."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
from typing import Dict, Any
from app.core.config import AppConfig


class StorageManager:
    """Manages application local file storage directories and checks capacity."""

    def __init__(self, config: AppConfig):
        self.config = config
        self.db_path = Path(config.storage.database_path)
        self.db_dir = self.db_path.parent
        self.articles_dir = Path(config.storage.articles_dir)
        self.assets_dir = Path(config.storage.media_dir)
        self.cache_dir = Path(config.storage.cache_dir)
        self.thumbnails_dir = Path(config.storage.thumbnails_dir)
        self.logs_dir = Path(config.storage.logs_dir)

    def init_directories(self) -> None:
        """Create all required data storage directories if they do not exist."""
        directories = [
            self.db_dir,
            self.articles_dir,
            self.assets_dir,
            self.cache_dir,
            self.thumbnails_dir,
            self.logs_dir,
        ]
        for directory in directories:
            directory.mkdir(parents=True, exist_ok=True)

    def get_storage_stats(self) -> Dict[str, Any]:
        """Query storage usage and capacity."""
        self.init_directories()
        check_path = self.articles_dir
        if not check_path.exists():
            check_path = Path(".")

        total, used, free = shutil.disk_usage(check_path)
        return {
            "status": "healthy",
            "total_bytes": total,
            "used_bytes": used,
            "free_bytes": free,
            "free_gb": round(free / (1024**3), 2),
            "directories": {
                "database_dir": str(self.db_dir),
                "articles_dir": str(self.articles_dir),
                "assets_dir": str(self.assets_dir),
                "thumbnails_dir": str(self.thumbnails_dir),
                "cache_dir": str(self.cache_dir),
                "logs_dir": str(self.logs_dir),
            },
        }

