"""Health and System Information Endpoints."""

from __future__ import annotations

from typing import Any, Dict
from fastapi import APIRouter, Depends, Request
from pydantic import BaseModel

router = APIRouter(tags=["Health & System"])


class HealthResponse(BaseModel):
    service_status: str
    application_version: str
    database_status: str
    storage_status: str


class SystemInfoResponse(BaseModel):
    server_version: str
    supported_api_version: str
    storage_capacity: Dict[str, Any]
    configuration: Dict[str, Any]


@router.get("/health", response_model=HealthResponse)
async def get_health(request: Request):
    """Health check endpoint verifying service, database, and storage state."""
    db_manager = request.app.state.db_manager
    storage_manager = request.app.state.storage_manager

    db_healthy = await db_manager.check_health()
    db_status = "connected" if db_healthy else "disconnected"

    try:
        storage_stats = storage_manager.get_storage_stats()
        storage_status = storage_stats.get("status", "healthy")
    except Exception:
        storage_status = "error"

    service_status = "healthy" if (db_healthy and storage_status == "healthy") else "degraded"

    return HealthResponse(
        service_status=service_status,
        application_version="0.1.0",
        database_status=db_status,
        storage_status=storage_status,
    )


@router.get("/system/info", response_model=SystemInfoResponse)
async def get_system_info(request: Request):
    """System information endpoint returning sanitized configuration and storage capacity."""
    config = request.app.state.config
    storage_manager = request.app.state.storage_manager

    sanitized_config = config.get_sanitized_dict()
    storage_stats = storage_manager.get_storage_stats()

    return SystemInfoResponse(
        server_version="0.1.0",
        supported_api_version="v1",
        storage_capacity=storage_stats,
        configuration=sanitized_config,
    )

