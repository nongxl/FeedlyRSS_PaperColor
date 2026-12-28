"""Device Authentication and API Version Verification Dependency."""

from __future__ import annotations

import logging
from datetime import datetime, timezone
from typing import Optional
from fastapi import Header, HTTPException, Request
from sqlalchemy import select
from sqlalchemy.ext.asyncio import AsyncSession

from app.core.exceptions import SecurityException
from app.models.entities import Device

logger = logging.getLogger("paperfeed.auth")


async def get_authenticated_device(
    request: Request,
    x_device_token: Optional[str] = Header(None, alias="X-Device-Token"),
    x_device_uid: Optional[str] = Header(None, alias="X-Device-UID"),
    x_api_version: Optional[str] = Header("v1", alias="X-API-Version"),
) -> Device:
    """Validate device credentials, token revocation, and API version compatibility."""
    # 1. Check API Version
    if x_api_version and x_api_version.lower() != "v1":
        raise HTTPException(
            status_code=400,
            detail=f"Incompatible API Version '{x_api_version}'. Server supports 'v1'.",
        )

    db_manager = request.app.state.db_manager
    config = request.app.state.config

    token = x_device_token or (request.headers.get("x-device-token"))

    async with db_manager.session_factory() as session:
        # Check against database devices
        if token:
            stmt = select(Device).where(Device.auth_token == token)
            device = (await session.execute(stmt)).scalar_one_or_none()
            if device:
                if device.is_revoked:
                    raise SecurityException("Device token has been revoked.", detail="Please re-pair the device.")
                device.last_seen_at = datetime.now(timezone.utc)
                await session.commit()
                return device

        # Fallback to configured pre-shared token in development mode
        if token and token == config.device.device_token:
            stmt = select(Device).where(Device.auth_token == token)
            device = (await session.execute(stmt)).scalar_one_or_none()
            if not device:
                # Create pre-shared device
                device = Device(
                    device_uid=x_device_uid or "preshared-device-01",
                    name="Pre-shared Configured Device",
                    auth_token=token,
                    firmware_version="v0.1.0",
                    last_seen_at=datetime.now(timezone.utc),
                )
                session.add(device)
                await session.commit()
                await session.refresh(device)
            return device

        # If in development mode and no token was provided, allow fallback to first device or auto-provision
        if config.server.environment == "development" and not token:
            stmt = select(Device).order_by(Device.id.asc()).limit(1)
            device = (await session.execute(stmt)).scalar_one_or_none()
            if device:
                return device
            else:
                # Auto-provision a default PaperColor device so Web Admin operations work out-of-the-box
                device = Device(
                    device_uid=x_device_uid or "papercolor-default",
                    name="PaperColor Reader",
                    auth_token=config.device.device_token or "papercolor-sync-token",
                    firmware_version="v1.0.0",
                    last_seen_at=datetime.now(timezone.utc),
                )
                session.add(device)
                await session.commit()
                await session.refresh(device)
                logger.info("Auto-provisioned default device '%s' (ID: %d)", device.name, device.id)
                return device

    raise SecurityException("Unauthorized device. Missing or invalid X-Device-Token.")

