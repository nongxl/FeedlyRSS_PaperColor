"""FastAPI Middlewares and Exception Handlers."""

from __future__ import annotations

import logging
from datetime import datetime, timezone
from fastapi import FastAPI, Request
from fastapi.exceptions import RequestValidationError
from fastapi.responses import JSONResponse
from starlette.exceptions import HTTPException as StarletteHTTPException
from app.core.exceptions import PaperFeedException

logger = logging.getLogger("paperfeed.middleware")


def get_current_iso_time() -> str:
    """Return formatted UTC ISO string."""
    return datetime.now(timezone.utc).isoformat()


def register_error_handlers(app: FastAPI) -> None:
    """Register custom JSON error response handlers conforming to API.md."""

    @app.exception_handler(PaperFeedException)
    async def paperfeed_exception_handler(request: Request, exc: PaperFeedException):
        logger.warning(
            "PaperFeedException caught: code=%s, message=%s, path=%s",
            exc.code,
            exc.message,
            request.url.path,
        )
        status_code = 400
        if 40000 <= exc.code < 50000:
            if exc.code == 40101:
                status_code = 401
            elif exc.code == 40401:
                status_code = 404
            else:
                status_code = 400
        elif exc.code >= 50000:
            status_code = 500

        return JSONResponse(
            status_code=status_code,
            content={
                "code": exc.code,
                "message": exc.message,
                "detail": exc.detail,
                "timestamp": get_current_iso_time(),
            },
        )

    @app.exception_handler(RequestValidationError)
    async def validation_exception_handler(request: Request, exc: RequestValidationError):
        logger.warning("Validation error on %s: %s", request.url.path, exc.errors())
        return JSONResponse(
            status_code=422,
            content={
                "code": 40001,
                "message": "Validation Error",
                "detail": str(exc.errors()),
                "timestamp": get_current_iso_time(),
            },
        )

    @app.exception_handler(StarletteHTTPException)
    async def http_exception_handler(request: Request, exc: StarletteHTTPException):
        return JSONResponse(
            status_code=exc.status_code,
            content={
                "code": exc.status_code * 100,
                "message": exc.detail,
                "detail": exc.detail,
                "timestamp": get_current_iso_time(),
            },
        )

    @app.exception_handler(Exception)
    async def global_exception_handler(request: Request, exc: Exception):
        logger.error("Unhandled server exception on %s: %s", request.url.path, exc, exc_info=True)
        return JSONResponse(
            status_code=500,
            content={
                "code": 50001,
                "message": "Internal Server Error",
                "detail": "An unexpected error occurred. Please check server logs.",
                "timestamp": get_current_iso_time(),
            },
        )

