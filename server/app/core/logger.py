"""Structured and Redacted Logging System."""

from __future__ import annotations

import logging
import os
import re
from pathlib import Path
from typing import Optional
from app.core.config import AppConfig


class SensitiveDataFilter(logging.Filter):
    """Filters out passwords, secret keys, and bearer/device tokens from logs."""

    PATTERNS = [
        re.compile(r"(password[\"':\s=]+)([^\"'\s,;&]+)", re.IGNORECASE),
        re.compile(r"(token[\"':\s=]+)([^\"'\s,;&]+)", re.IGNORECASE),
        re.compile(r"(secret_key[\"':\s=]+)([^\"'\s,;&]+)", re.IGNORECASE),
        re.compile(r"(authorization:\s*bearer\s+)([^\"'\s,;&]+)", re.IGNORECASE),
    ]

    def filter(self, record: logging.LogRecord) -> bool:
        if isinstance(record.msg, str):
            for pattern in self.PATTERNS:
                record.msg = pattern.sub(r"\1***REDACTED***", record.msg)
        return True


def setup_logger(config: AppConfig) -> logging.Logger:
    """Initialize root logger with file rotation and sensitive redaction."""
    log_level = getattr(logging, config.server.log_level.upper(), logging.INFO)
    logger = logging.getLogger("paperfeed")
    logger.setLevel(log_level)

    # Avoid duplicate handlers on re-initialization
    if logger.handlers:
        return logger

    formatter = logging.Formatter(
        fmt="%(asctime)s [%(levelname)s] [%(name)s] %(message)s",
        datefmt="%Y-%m-%d %H:%M:%S",
    )

    sensitive_filter = SensitiveDataFilter()

    # Console Handler
    console_handler = logging.StreamHandler()
    console_handler.setLevel(log_level)
    console_handler.setFormatter(formatter)
    console_handler.addFilter(sensitive_filter)
    logger.addHandler(console_handler)

    # File Handler
    logs_dir = Path(config.storage.logs_dir)
    try:
        logs_dir.mkdir(parents=True, exist_ok=True)
        file_handler = logging.FileHandler(
            logs_dir / "server.log", encoding="utf-8"
        )
        file_handler.setLevel(log_level)
        file_handler.setFormatter(formatter)
        file_handler.addFilter(sensitive_filter)
        logger.addHandler(file_handler)
    except Exception as e:
        logger.warning("Could not set up log file handler: %s", e)

    return logger

