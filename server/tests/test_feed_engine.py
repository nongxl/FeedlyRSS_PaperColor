"""Comprehensive Unit and Integration Tests for Feed Engine (Phase 2)."""

from pathlib import Path
import pytest
import respx
import httpx
from httpx import ASGITransport, AsyncClient

from app.core.config import AppConfig
from app.adapters.opml import parse_opml, export_opml, OpmlFeedItem
from app.adapters.parser import parse_feed_content
from app.adapters.proxy import resolve_proxy_for_url
from app.adapters.fetcher import FeedFetcher
from app.models.entities import Feed, Article
from app.services.feed_service import FeedService
from app.main import create_app

SAMPLE_RSS_2 = """<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0">
  <channel>
    <title>Tech News</title>
    <link>https://technews.example.com</link>
    <description>Daily Technology News</description>
    <item>
      <title>PaperColor Released</title>
      <link>https://technews.example.com/posts/1</link>
      <guid>post-101</guid>
      <author>Alice</author>
      <description>Spectra 6 e-paper display is here.</description>
      <pubDate>Wed, 04 Nov 2026 12:00:00 GMT</pubDate>
      <enclosure url="https://technews.example.com/img/1.png" type="image/png" length="12345"/>
    </item>
    <item>
      <title>Article Without Explicit GUID</title>
      <link>https://technews.example.com/posts/2</link>
      <description>Deterministic hash GUID generated.</description>
      <pubDate>Wed, 04 Nov 2026 13:00:00 GMT</pubDate>
    </item>
  </channel>
</rss>
"""

SAMPLE_ATOM = """<?xml version="1.0" encoding="utf-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title>Atom Feed Example</title>
  <link href="https://atom.example.com"/>
  <entry>
    <title>Atom Entry 1</title>
    <link href="https://atom.example.com/entry/1"/>
    <id>urn:uuid:1225c695-cfb8-4ebb-aaaa-80da344efa6a</id>
    <updated>2026-11-04T10:00:00Z</updated>
    <author><name>Bob</name></author>
    <summary>Atom summary content.</summary>
  </entry>
</feed>
"""

SAMPLE_OPML = """<?xml version="1.0" encoding="UTF-8"?>
<opml version="2.0">
  <head><title>My Subscriptions</title></head>
  <body>
    <outline text="Technology" title="Technology">
      <outline type="rss" text="Tech News" title="Tech News" xmlUrl="https://tech.example.com/rss" htmlUrl="https://tech.example.com"/>
    </outline>
    <outline type="rss" text="Direct Feed" title="Direct Feed" xmlUrl="https://direct.example.com/rss"/>
  </body>
</opml>
"""


def test_rss_and_atom_parser():
    """Verify RSS 2.0 and Atom feeds are properly normalized."""
    rss_parsed = parse_feed_content(SAMPLE_RSS_2)
    assert rss_parsed.title == "Tech News"
    assert len(rss_parsed.entries) == 2
    assert rss_parsed.entries[0].guid == "post-101"
    assert rss_parsed.entries[0].author == "Alice"
    assert rss_parsed.entries[0].enclosure_url == "https://technews.example.com/img/1.png"
    # Deterministic fallback GUID
    assert rss_parsed.entries[1].guid.startswith("urn:hash:")

    atom_parsed = parse_feed_content(SAMPLE_ATOM)
    assert atom_parsed.title == "Atom Feed Example"
    assert len(atom_parsed.entries) == 1
    assert atom_parsed.entries[0].author == "Bob"
    assert "Atom summary" in atom_parsed.entries[0].summary


def test_opml_import_and_export():
    """Verify OPML parsing preserves category hierarchy and export generates valid XML."""
    result = parse_opml(SAMPLE_OPML)
    assert result.total_found == 2
    assert len(result.errors) == 0

    tech_item = next(i for i in result.items if i.title == "Tech News")
    assert tech_item.category == "Technology"
    assert tech_item.xml_url == "https://tech.example.com/rss"

    direct_item = next(i for i in result.items if i.title == "Direct Feed")
    assert direct_item.category is None

    # Export
    exported = export_opml(result.items)
    assert 'xmlUrl="https://tech.example.com/rss"' in exported
    assert 'text="Technology"' in exported


def test_proxy_resolution_rules():
    """Verify proxy resolution matches direct, domain override, and default policies."""
    config = AppConfig()
    config.proxy.default.enabled = True
    config.proxy.default.type = "socks5"
    config.proxy.default.host = "127.0.0.1"
    config.proxy.default.port = 10808
    config.proxy.overrides.append(
        type("Rule", (), {"domain": "nyt.com", "type": "http", "host": "10.0.0.1", "port": 8888, "username": "", "password": ""})()
    )

    # 1. Feed configured with direct policy
    assert resolve_proxy_for_url("https://nyt.com/rss", proxy_policy="direct", config=config) is None

    # 2. Feed configured with custom proxy
    assert resolve_proxy_for_url(
        "https://any.com/rss", proxy_policy="custom", custom_proxy_url="http://custom:3128", config=config
    ) == "http://custom:3128"

    # 3. Domain override match
    assert resolve_proxy_for_url("https://sub.nyt.com/feed", proxy_policy="default", config=config) == "http://10.0.0.1:8888"

    # 4. Global default match
    assert resolve_proxy_for_url("https://other.com/feed", proxy_policy="default", config=config) == "socks5://127.0.0.1:10808"


@pytest.mark.asyncio
@respx.mock
async def test_feed_refresh_and_deduplication(tmp_path: Path):
    """Verify feed refresh extracts articles and subsequent refreshes deduplicate."""
    db_file = tmp_path / "test_engine.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)

    app = create_app(config, enable_scheduler=False)

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            session_factory = app.state.db_manager.session_factory
            fetcher = app.state.fetcher

            # Mock remote feed response
            respx.get("https://technews.example.com/rss").mock(
                return_value=httpx.Response(200, text=SAMPLE_RSS_2, headers={"ETag": '"etag-v1"'})
            )

            # 1. Create Feed in DB
            async with session_factory() as session:
                feed = await FeedService.create_feed(
                    session=session,
                    url="https://technews.example.com/rss",
                    title="Tech News",
                    category="Tech",
                )
                feed_id = feed.id

            # 2. First refresh -> 2 new articles
            async with session_factory() as session:
                res1 = await FeedService.refresh_single_feed(session, feed_id, fetcher)
                assert res1["status"] == "updated"
                assert res1["new_articles"] == 2

            # 3. Second refresh with 304 Not Modified -> 0 new articles
            respx.get("https://technews.example.com/rss").mock(
                return_value=httpx.Response(304)
            )
            async with session_factory() as session:
                res2 = await FeedService.refresh_single_feed(session, feed_id, fetcher)
                assert res2["status"] == "not_modified"
                assert res2["new_articles"] == 0

            # 4. Third refresh with 200 OK (same content) -> deduplicated, 0 new articles
            respx.get("https://technews.example.com/rss").mock(
                return_value=httpx.Response(200, text=SAMPLE_RSS_2)
            )
            async with session_factory() as session:
                res3 = await FeedService.refresh_single_feed(session, feed_id, fetcher)
                assert res3["status"] == "updated"
                assert res3["new_articles"] == 0


@pytest.mark.asyncio
@respx.mock
async def test_failure_isolation(tmp_path: Path):
    """Verify a failing feed does not affect other feeds during batch refresh."""
    db_file = tmp_path / "test_isolation.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)

    app = create_app(config, enable_scheduler=False)

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            session_factory = app.state.db_manager.session_factory
            fetcher = app.state.fetcher

            # Feed A succeeds, Feed B fails with 500
            respx.get("https://ok.example.com/rss").mock(
                return_value=httpx.Response(200, text=SAMPLE_ATOM)
            )
            respx.get("https://broken.example.com/rss").mock(
                return_value=httpx.Response(500)
            )

            async with session_factory() as session:
                feed_a = await FeedService.create_feed(session, url="https://ok.example.com/rss", title="OK Feed")
                feed_b = await FeedService.create_feed(session, url="https://broken.example.com/rss", title="Broken Feed")

            batch_res = await FeedService.refresh_all_active_feeds(session_factory, fetcher)
            assert batch_res["total_feeds"] == 2
            assert batch_res["successful_feeds"] == 1
            assert batch_res["failed_feeds"] == 1
            assert batch_res["total_new_articles"] == 1

            # Check error recorded on feed_b
            async with session_factory() as session:
                b_updated = await FeedService.get_feed(session, feed_b.id)
                assert b_updated.failure_count == 1
                assert "HTTPStatusError" in (b_updated.last_error or "")


@pytest.mark.asyncio
async def test_feed_rest_endpoints(tmp_path: Path):
    """Verify REST API CRUD, OPML import/export, and refresh endpoints."""
    db_file = tmp_path / "test_api.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)

    app = create_app(config, enable_scheduler=False)

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            # 1. Create feed
            create_resp = await client.post(
                "/api/v1/feeds",
                json={
                    "url": "https://api-feed.example.com/rss",
                    "title": "API Feed",
                    "category": "Dev",
                    "proxy_policy": "direct",
                },
            )
            assert create_resp.status_code == 201
            feed_data = create_resp.json()
            feed_id = feed_data["id"]
            assert feed_data["title"] == "API Feed"
            assert feed_data["category"] == "Dev"

            # 2. List feeds
            list_resp = await client.get("/api/v1/feeds?category=Dev")
            assert list_resp.status_code == 200
            assert len(list_resp.json()) == 1

            # 3. Update feed
            update_resp = await client.put(
                f"/api/v1/feeds/{feed_id}",
                json={"title": "Updated API Feed", "category": "General"},
            )
            assert update_resp.status_code == 200
            assert update_resp.json()["title"] == "Updated API Feed"

            # 4. OPML import
            files = {"file": ("test.opml", SAMPLE_OPML.encode("utf-8"), "application/xml")}
            import_resp = await client.post("/api/v1/feeds/import/opml", files=files)
            assert import_resp.status_code == 200
            import_data = import_resp.json()
            assert import_data["imported"] == 2

            # 5. OPML export
            export_resp = await client.get("/api/v1/feeds/export/opml")
            assert export_resp.status_code == 200
            assert "opml" in export_resp.text

            # 6. Delete feed
            del_resp = await client.delete(f"/api/v1/feeds/{feed_id}")
            assert del_resp.status_code == 204

