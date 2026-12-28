"""PaperFeed Server Configuration Module.

Supports YAML configuration files with environment variable overrides and
sensitive field redaction.
"""

from __future__ import annotations

import os
from pathlib import Path
from typing import Any, Dict, List, Literal, Optional
import yaml
from pydantic import BaseModel, Field
from pydantic_settings import BaseSettings


class ProxyRule(BaseModel):
    domain: str
    type: Literal["direct", "http", "socks5"] = "socks5"
    host: str = "127.0.0.1"
    port: int = 10808
    username: str = ""
    password: str = ""


class ProxyDefaultConfig(BaseModel):
    enabled: bool = False
    type: Literal["direct", "http", "socks5"] = "socks5"
    host: str = "127.0.0.1"
    port: int = 10808
    username: str = ""
    password: str = ""


class ProxyConfig(BaseModel):
    default: ProxyDefaultConfig = Field(default_factory=ProxyDefaultConfig)
    overrides: List[ProxyRule] = Field(default_factory=list)


class ServerConfig(BaseModel):
    host: str = "0.0.0.0"
    port: int = 8000
    base_url: str = "http://127.0.0.1:8000"
    log_level: Literal["DEBUG", "INFO", "WARNING", "ERROR", "CRITICAL"] = "INFO"
    secret_key: str = "default-insecure-dev-key"
    environment: Literal["development", "production", "test"] = "development"


class StorageConfig(BaseModel):
    database_path: str = "data/database/paperfeed.db"
    media_dir: str = "data/assets"
    cache_dir: str = "data/temp"
    articles_dir: str = "data/articles"
    thumbnails_dir: str = "data/thumbnails"
    logs_dir: str = "data/logs"
    cleanup_enabled: bool = True
    article_retention_days: int = 30
    cleanup_interval_hours: int = 24


class FeedEngineConfig(BaseModel):
    refresh_interval_minutes: int = 60
    request_timeout_seconds: int = 30
    max_concurrent_fetches: int = 8
    user_agent: str = "PaperFeed/0.1.0 (+https://github.com/user/paperfeed)"


class ArticleEngineConfig(BaseModel):
    extract_full_content: bool = True
    min_reading_words_per_minute: int = 250
    max_concurrent_articles: int = 6


class ReadingQueueConfig(BaseModel):
    fresh_window_hours: int = 48
    backlog_window_days: int = 14
    target_inventory_minutes: int = 120
    low_inventory_threshold_minutes: int = 45
    min_guaranteed_minutes: int = 30
    fresh_ratio: float = 0.6
    max_articles_per_feed: int = 3


class DisplayTargetConfig(BaseModel):
    width: int = 400
    height: int = 600
    color_palette: str = "spectra_6"
    dither_algorithm: str = "floyd_steinberg"


class MediaEngineConfig(BaseModel):
    target_display: DisplayTargetConfig = Field(default_factory=DisplayTargetConfig)
    max_image_dimension_px: int = 1200
    generate_qr_code: bool = True
    max_concurrent_downloads: int = 6


class DeviceLimitsConfig(BaseModel):
    max_stored_articles: int = 100
    max_media_storage_mb: int = 2048


class DeviceConfig(BaseModel):
    device_token: str = "papercolor-sync-token"
    pairing_code: str = "PAPERCOLOR-PAIR"
    sync_batch_size: int = 20
    poll_interval_seconds: int = 1800
    wifi_timeout_seconds: int = 45
    sync_window_start: str = "06:00"
    sync_window_end: str = "23:00"
    cache_limits: DeviceLimitsConfig = Field(default_factory=DeviceLimitsConfig)


class AppConfig(BaseModel):
    server: ServerConfig = Field(default_factory=ServerConfig)
    storage: StorageConfig = Field(default_factory=StorageConfig)
    proxy: ProxyConfig = Field(default_factory=ProxyConfig)
    feed_engine: FeedEngineConfig = Field(default_factory=FeedEngineConfig)
    article_engine: ArticleEngineConfig = Field(default_factory=ArticleEngineConfig)
    reading_queue: ReadingQueueConfig = Field(default_factory=ReadingQueueConfig)
    media_engine: MediaEngineConfig = Field(default_factory=MediaEngineConfig)
    device: DeviceConfig = Field(default_factory=DeviceConfig)

    def get_sanitized_dict(self) -> Dict[str, Any]:
        """Return configuration dictionary with sensitive tokens and passwords redacted."""
        data = self.model_dump()

        # Redact server secret
        if "server" in data and "secret_key" in data["server"]:
            val = data["server"]["secret_key"]
            data["server"]["secret_key"] = "***REDACTED***" if val else ""

        # Redact proxy passwords
        if "proxy" in data:
            if "default" in data["proxy"] and "password" in data["proxy"]["default"]:
                if data["proxy"]["default"]["password"]:
                    data["proxy"]["default"]["password"] = "***REDACTED***"
            if "overrides" in data["proxy"]:
                for rule in data["proxy"]["overrides"]:
                    if rule.get("password"):
                        rule["password"] = "***REDACTED***"

        # Redact device tokens and pairing code
        if "device" in data:
            if "device_token" in data["device"]:
                val = data["device"]["device_token"]
                data["device"]["device_token"] = "***REDACTED***" if val else ""
            if "pairing_code" in data["device"]:
                val = data["device"]["pairing_code"]
                data["device"]["pairing_code"] = "***REDACTED***" if val else ""

        return data


def resolve_config_path(config_path: Optional[str | Path] = None) -> Optional[Path]:
    """Locate active configuration YAML file path."""
    if config_path:
        return Path(config_path)
    if os.getenv("PAPERFEED_CONFIG_PATH"):
        return Path(os.getenv("PAPERFEED_CONFIG_PATH"))

    candidates = [
        Path("config/config.yaml"),
        Path("../config/config.yaml"),
        Path("config/config.example.yaml"),
        Path("../config/config.example.yaml"),
    ]
    for candidate in candidates:
        if candidate.exists():
            return candidate
    return None


def save_reading_queue_settings(config: AppConfig, config_path: Optional[str | Path] = None) -> Optional[Path]:
    """Persist reading_queue settings back to the active config.yaml file."""
    target_path = resolve_config_path(config_path)
    if target_path is None:
        return None
    # Avoid mutating the example template directly if config.yaml doesn't exist yet
    if target_path.name == "config.example.yaml":
        target_path = target_path.with_name("config.yaml")

    data: Dict[str, Any] = {}
    if target_path.exists():
        with open(target_path, "r", encoding="utf-8") as f:
            loaded = yaml.safe_load(f)
            if isinstance(loaded, dict):
                data = loaded

    data["reading_queue"] = config.reading_queue.model_dump()
    target_path.parent.mkdir(parents=True, exist_ok=True)
    with open(target_path, "w", encoding="utf-8") as f:
        yaml.safe_dump(data, f, allow_unicode=True, sort_keys=False)
    return target_path


def save_concurrency_settings(config: AppConfig, config_path: Optional[str | Path] = None) -> Optional[Path]:
    """Persist concurrency settings (feed/article/media) back to the active config.yaml file."""
    target_path = resolve_config_path(config_path)
    if target_path is None:
        return None
    if target_path.name == "config.example.yaml":
        target_path = target_path.with_name("config.yaml")

    data: Dict[str, Any] = {}
    if target_path.exists():
        with open(target_path, "r", encoding="utf-8") as f:
            loaded = yaml.safe_load(f)
            if isinstance(loaded, dict):
                data = loaded

    data["feed_engine"] = config.feed_engine.model_dump()
    data["article_engine"] = config.article_engine.model_dump()
    data["media_engine"] = config.media_engine.model_dump()
    target_path.parent.mkdir(parents=True, exist_ok=True)
    with open(target_path, "w", encoding="utf-8") as f:
        yaml.safe_dump(data, f, allow_unicode=True, sort_keys=False)
    return target_path


def load_config(config_path: Optional[str | Path] = None) -> AppConfig:
    """Load configuration from YAML file and apply environment variable overrides."""
    target_path = resolve_config_path(config_path)

    data: Dict[str, Any] = {}
    if target_path and target_path.exists():
        with open(target_path, "r", encoding="utf-8") as f:
            loaded = yaml.safe_load(f)
            if isinstance(loaded, dict):
                data = loaded

    # Anchor relative storage paths to project root (where config/ resides)
    if target_path:
        project_root = target_path.resolve().parent.parent
        if "storage" in data and isinstance(data["storage"], dict):
            for key in ["database_path", "media_dir", "cache_dir", "articles_dir", "thumbnails_dir", "logs_dir"]:
                if key in data["storage"] and data["storage"][key]:
                    p = Path(data["storage"][key])
                    if not p.is_absolute():
                        data["storage"][key] = str(project_root / p).replace("\\", "/")

    config = AppConfig(**data)

    # Environment variable overrides
    env_env = os.getenv("PAPERFEED_ENV")
    if env_env:
        config.server.environment = env_env  # type: ignore

    env_port = os.getenv("PAPERFEED_PORT")
    if env_port and env_port.isdigit():
        config.server.port = int(env_port)

    env_host = os.getenv("PAPERFEED_HOST")
    if env_host:
        config.server.host = env_host

    env_secret = os.getenv("PAPERFEED_SECRET_KEY")
    if env_secret:
        config.server.secret_key = env_secret

    # Security check for production
    if config.server.environment == "production":
        if config.server.secret_key in ("", "default-insecure-dev-key", "change-this-to-a-secure-random-string-in-production"):
            raise ValueError(
                "Security Alert: Production environment must configure a secure, unique secret_key."
            )

    return config

