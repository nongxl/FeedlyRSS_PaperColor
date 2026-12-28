"""PaperFeed Custom Exception Definitions."""

from __future__ import annotations

from typing import Any, Optional


class PaperFeedException(Exception):
    """Base exception for PaperFeed system."""

    def __init__(
        self,
        message: str,
        code: int = 50001,
        detail: Optional[str] = None,
        extra: Optional[Any] = None,
    ):
        super().__init__(message)
        self.message = message
        self.code = code
        self.detail = detail or message
        self.extra = extra


class ConfigurationException(PaperFeedException):
    """Raised when configuration validation or file parsing fails."""

    def __init__(self, message: str, detail: Optional[str] = None):
        super().__init__(message=message, code=40001, detail=detail)


class SecurityException(PaperFeedException):
    """Raised when security or authentication verification fails."""

    def __init__(self, message: str, detail: Optional[str] = None):
        super().__init__(message=message, code=40101, detail=detail)


class ResourceNotFoundException(PaperFeedException):
    """Raised when requested entity is not found."""

    def __init__(self, message: str, detail: Optional[str] = None):
        super().__init__(message=message, code=40401, detail=detail)


class DatabaseException(PaperFeedException):
    """Raised on critical database connectivity or operation failures."""

    def __init__(self, message: str, detail: Optional[str] = None):
        super().__init__(message=message, code=50002, detail=detail)

