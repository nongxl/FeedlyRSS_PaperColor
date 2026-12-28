"""Integration tests for Health and System Information REST endpoints."""

from pathlib import Path
import pytest
from httpx import ASGITransport, AsyncClient
from app.core.config import AppConfig
from app.main import create_app


@pytest.mark.asyncio
async def test_health_endpoint(tmp_path: Path):
    """Verify /api/v1/health returns healthy status for service, db, and storage."""
    db_file = tmp_path / "health_test.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)
    config.storage.articles_dir = str(tmp_path / "articles")
    config.storage.media_dir = str(tmp_path / "assets")
    config.storage.cache_dir = str(tmp_path / "temp")
    config.storage.logs_dir = str(tmp_path / "logs")

    app = create_app(config)

    # Use lifespan context during client execution
    async with AsyncClient(
        transport=ASGITransport(app=app), base_url="http://test"
    ) as client:
        # Trigger startup lifespan manually by entering app state
        async with app.router.lifespan_context(app):
            response = await client.get("/api/v1/health")
            assert response.status_code == 200
            data = response.json()
            assert data["service_status"] == "healthy"
            assert data["application_version"] == "0.1.0"
            assert data["database_status"] == "connected"
            assert data["storage_status"] == "healthy"


@pytest.mark.asyncio
async def test_system_info_endpoint_redacts_secrets(tmp_path: Path):
    """Verify /api/v1/system/info returns capacity and redacts secret keys."""
    db_file = tmp_path / "info_test.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)
    config.storage.articles_dir = str(tmp_path / "articles")
    config.storage.media_dir = str(tmp_path / "assets")
    config.storage.cache_dir = str(tmp_path / "temp")
    config.storage.logs_dir = str(tmp_path / "logs")
    config.server.secret_key = "super-secret-key-999"
    config.device.device_token = "secret-token-xyz"

    app = create_app(config)

    async with AsyncClient(
        transport=ASGITransport(app=app), base_url="http://test"
    ) as client:
        async with app.router.lifespan_context(app):
            response = await client.get("/api/v1/system/info")
            assert response.status_code == 200
            data = response.json()
            assert data["server_version"] == "0.1.0"
            assert data["supported_api_version"] == "v1"
            assert "storage_capacity" in data
            assert data["storage_capacity"]["free_bytes"] > 0

            # Ensure secret redaction
            cfg = data["configuration"]
            assert cfg["server"]["secret_key"] == "***REDACTED***"
            assert cfg["device"]["device_token"] == "***REDACTED***"

