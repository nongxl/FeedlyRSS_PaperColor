"""Tests for PaperFeed Embedded Administrative Web Interface."""

from pathlib import Path
import pytest
from httpx import ASGITransport, AsyncClient
from app.core.config import AppConfig
from app.main import create_app


@pytest.fixture
def admin_config(tmp_path: Path) -> AppConfig:
    db_file = tmp_path / "test_admin.db"
    cfg = AppConfig()
    cfg.server.environment = "test"
    cfg.server.host = "127.0.0.1"
    cfg.server.port = 8000
    cfg.storage.database_path = str(db_file)
    cfg.storage.articles_dir = str(tmp_path / "articles")
    cfg.storage.media_dir = str(tmp_path / "assets")
    cfg.storage.cache_dir = str(tmp_path / "temp")
    cfg.storage.logs_dir = str(tmp_path / "logs")
    cfg.device.pairing_code = "ADMIN-TEST-2026"
    return cfg


@pytest.mark.asyncio
async def test_admin_dashboard_rendering(admin_config):
    app = create_app(config=admin_config, enable_scheduler=False)
    async with app.router.lifespan_context(app):
        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            # 1. Root path directly renders Admin Dashboard
            resp = await client.get("/")
            assert resp.status_code == 200
            assert "text/html" in resp.headers["content-type"]
            assert "PaperFeed" in resp.text

            # 2. /admin endpoint also renders Dashboard
            resp_admin = await client.get("/admin")
            assert resp_admin.status_code == 200
            assert "PaperFeed" in resp_admin.text
            assert "ADMIN-TEST-2026" in resp_admin.text
            assert 'action="/admin/feeds/add"' in resp_admin.text
            assert 'action="/admin/opml/upload"' in resp_admin.text

            # 3. Add feed from admin form
            post_resp = await client.post(
                "/admin/feeds/add",
                data={
                    "url": "https://example.com/rss.xml",
                    "title": "Example Admin Feed",
                    "category": "Tech",
                },
                follow_redirects=False,
            )
            assert post_resp.status_code == 303
            assert post_resp.headers["location"] == "/admin"

            # 4. Verify feed appears on dashboard
            after_resp = await client.get("/admin")
            assert "Example Admin Feed" in after_resp.text
            assert "https://example.com/rss.xml" in after_resp.text


@pytest.mark.asyncio
async def test_admin_opml_upload(admin_config):
    app = create_app(config=admin_config, enable_scheduler=False)
    sample_opml = """<?xml version="1.0" encoding="utf-8"?>
    <opml version="2.0">
      <head><title>Admin Test Subscriptions</title></head>
      <body>
        <outline text="Design" title="Design">
          <outline type="rss" text="Smashing Mag" title="Smashing Mag" xmlUrl="https://www.smashingmagazine.com/feed/" htmlUrl="https://www.smashingmagazine.com/"/>
        </outline>
      </body>
    </opml>"""

    async with app.router.lifespan_context(app):
        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            files = {
                "file": ("test_admin.opml", sample_opml.encode("utf-8"), "application/xml")
            }
            resp = await client.post("/admin/opml/upload", files=files, follow_redirects=False)
            assert resp.status_code == 303
            assert resp.headers["location"] == "/admin"

            # Verify imported feed on dashboard
            dash_resp = await client.get("/admin")
            assert "Smashing Mag" in dash_resp.text


@pytest.mark.asyncio
async def test_admin_concurrency_settings_update(tmp_path: Path, monkeypatch):
    """Verify concurrency settings form renders and POST updates config in memory and YAML."""
    config = AppConfig()
    config.server.environment = "test"
    config.storage.database_path = str(tmp_path / "test_admin_conc.db")
    config.storage.articles_dir = str(tmp_path / "articles")
    config.storage.media_dir = str(tmp_path / "media")

    yaml_file = tmp_path / "config.yaml"
    monkeypatch.setenv("PAPERFEED_CONFIG_PATH", str(yaml_file))

    app = create_app(config, enable_scheduler=False)

    async with app.router.lifespan_context(app):
        transport = ASGITransport(app=app)
        async with AsyncClient(transport=transport, base_url="http://test") as client:
            resp = await client.post(
                "/admin/settings/concurrency",
                data={
                    "max_concurrent_fetches": "12",
                    "max_concurrent_articles": "9",
                    "max_concurrent_downloads": "8",
                },
                follow_redirects=False,
            )
            assert resp.status_code == 303
            assert resp.headers["location"] == "/admin"

            assert config.feed_engine.max_concurrent_fetches == 12
            assert config.article_engine.max_concurrent_articles == 9
            assert config.media_engine.max_concurrent_downloads == 8
            assert yaml_file.exists()

            dash_resp = await client.get("/admin")
            assert resp.status_code == 303
            assert 'name="max_concurrent_fetches"' in dash_resp.text
            assert 'value="12"' in dash_resp.text
            assert 'value="9"' in dash_resp.text
            assert 'value="8"' in dash_resp.text
