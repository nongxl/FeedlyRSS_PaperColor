"""Comprehensive Unit and Integration Tests for Article Engine (Phase 3)."""

from pathlib import Path
import pytest
import respx
import httpx
from httpx import ASGITransport, AsyncClient

from app.core.config import AppConfig
from app.models.article_blocks import (
    CodeBlock,
    HeadingBlock,
    ImageBlock,
    ListBlock,
    ParagraphBlock,
    QuoteBlock,
)
from app.services.article_cleaner import html_to_blocks, clean_html_to_soup
from app.services.article_extractor import ArticleExtractor
from app.services.reading_calculator import calculate_article_stats
from app.services.feed_service import FeedService
from app.storage.article_storage import ArticleStorage
from app.main import create_app

SAMPLE_RICH_HTML = """
<!DOCTYPE html>
<html>
<head><title>Test Article</title></head>
<body>
  <div class="header-nav"><nav><a href="/">Home</a></nav></div>
  <script>console.log("malicious script");</script>
  <style>.ads { color: red; }</style>
  <div class="ad-container"><p>Buy something now!</p></div>
  
  <article>
    <h1>ESP32-S3 电子纸开发实践</h1>
    <p>随着电子纸屏幕分辨率和色彩技术的发展，离线阅读设备拥有了全新体验。</p>
    <figure>
      <img src="https://example.com/images/spectra6.jpg" alt="Spectra 6 屏幕" />
      <figcaption>Spectra 6 400x600 真实屏幕显示细节</figcaption>
    </figure>
    <h2>代码实现</h2>
    <p>以下为 PlatformIO 基础配置示例：</p>
    <pre><code class="language-ini">[env:m5stack-papercolor]
platform = espressif32
framework = arduino</code></pre>
    <blockquote>电子纸的核心在于离线与极简，而不是高刷新率。</blockquote>
    <ul>
      <li>低功耗</li>
      <li>防眩光</li>
      <li>色彩丰富</li>
    </ul>
  </article>
  
  <div class="social-share"><button>Share to Twitter</button></div>
  <footer><p>Copyright 2026</p></footer>
</body>
</html>
"""

PAYWALL_HTML = """
<!DOCTYPE html>
<html>
<body>
  <h1>Exclusive Investigation</h1>
  <p>First paragraph preview...</p>
  <div class="paywall-overlay">
    <h2>Subscribe to continue reading</h2>
    <p>This article is for subscribers only. Sign in to continue.</p>
  </div>
</body>
</html>
"""


def test_html_cleaning_and_block_conversion():
    """Verify scripts, ads, and navigation are removed, and tags map to structured blocks."""
    blocks = html_to_blocks(SAMPLE_RICH_HTML)

    # Verify disallowed content is stripped
    types = [b.type for b in blocks]
    assert "heading" in types
    assert "paragraph" in types
    assert "image" in types
    assert "code" in types
    assert "quote" in types
    assert "list" in types

    # Check first heading
    h1 = blocks[0]
    assert isinstance(h1, HeadingBlock)
    assert h1.level == 1
    assert "ESP32-S3" in h1.text

    # Check image and caption
    img_block = next(b for b in blocks if isinstance(b, ImageBlock))
    assert img_block.src == "https://example.com/images/spectra6.jpg"
    assert img_block.alt == "Spectra 6 屏幕"
    assert "真实屏幕显示细节" in (img_block.caption or "")

    # Check code block
    code_block = next(b for b in blocks if isinstance(b, CodeBlock))
    assert code_block.language == "ini"
    assert "[env:m5stack-papercolor]" in code_block.code

    # Check quote block
    quote_block = next(b for b in blocks if isinstance(b, QuoteBlock))
    assert "电子纸的核心在于离线" in quote_block.text

    # Check list block
    list_block = next(b for b in blocks if isinstance(b, ListBlock))
    assert len(list_block.items) == 3
    assert "低功耗" in list_block.items[0]

    # Verify no ads or scripts leaked
    all_texts = " ".join([getattr(b, "text", "") for b in blocks])
    assert "Buy something now!" not in all_texts
    assert "malicious script" not in all_texts


def test_reading_time_calculation():
    """Verify CJK and Latin word count and reading time models."""
    blocks = html_to_blocks(SAMPLE_RICH_HTML)
    words, reading_mins = calculate_article_stats(blocks)

    assert words > 20
    assert reading_mins >= 1

    # Test long Chinese text
    long_chinese_blocks = [
        ParagraphBlock(text="测试" * 700)  # 1400 Chinese characters (~4 mins at 350 wpm)
    ]
    cjk_words, cjk_mins = calculate_article_stats(long_chinese_blocks)
    assert cjk_words == 1400
    assert cjk_mins == 4


@pytest.mark.asyncio
@respx.mock
async def test_article_extractor_readability_and_paywall_fallback():
    """Verify Readability extraction, restriction detection, and summary fallback."""
    config = AppConfig()
    extractor = ArticleExtractor(config)

    # 1. Normal Article: Readability extracts full content
    respx.get("https://example.com/posts/rich").mock(
        return_value=httpx.Response(200, text=SAMPLE_RICH_HTML)
    )
    result_full = await extractor.extract("https://example.com/posts/rich")
    assert result_full.content_status == "FULL"
    assert result_full.html_content is not None
    assert "ESP32-S3" in result_full.html_content

    # 2. Paywalled Article: Marked RESTRICTED and falls back to summary
    respx.get("https://example.com/posts/paywalled").mock(
        return_value=httpx.Response(200, text=PAYWALL_HTML)
    )
    result_paywall = await extractor.extract(
        "https://example.com/posts/paywalled",
        rss_summary="Short preview from RSS feed."
    )
    assert result_paywall.content_status == "RESTRICTED"
    assert result_paywall.html_content == "Short preview from RSS feed."

    # 3. HTTP 403 Forbidden: Marked RESTRICTED and falls back to summary
    respx.get("https://example.com/posts/forbidden").mock(
        return_value=httpx.Response(403)
    )
    result_forbidden = await extractor.extract(
        "https://example.com/posts/forbidden",
        rss_summary="Forbidden article summary fallback."
    )
    assert result_forbidden.content_status == "RESTRICTED"
    assert result_forbidden.html_content == "Forbidden article summary fallback."


@pytest.mark.asyncio
@respx.mock
async def test_article_storage_and_rest_api(tmp_path: Path):
    """Verify end-to-end extraction, standalone disk JSON persistence, and REST endpoints."""
    db_file = tmp_path / "test_article_app.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)
    config.storage.articles_dir = str(tmp_path / "articles")

    app = create_app(config, enable_scheduler=False)

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            session_factory = app.state.db_manager.session_factory

            # Mock target article webpage
            respx.get("https://technews.example.com/posts/hardware").mock(
                return_value=httpx.Response(200, text=SAMPLE_RICH_HTML)
            )

            # 1. Setup Feed and Article in DB
            async with session_factory() as session:
                feed = await FeedService.create_feed(
                    session=session,
                    url="https://technews.example.com/rss",
                    title="Hardware News",
                    category="Hardware",
                )
                from app.models.entities import Article
                article = Article(
                    feed_id=feed.id,
                    guid="art-guid-001",
                    original_url="https://technews.example.com/posts/hardware",
                    title="ESP32-S3 电子纸开发实践",
                    author="Bob",
                    summary="ESP32-S3 与 Spectra 6 电子纸实践导读",
                    content_hash="initial-hash",
                    status="pending",
                )
                session.add(article)
                await session.commit()
                article_id = article.id

            # 2. Extract article via POST /api/v1/articles/{id}/extract
            extract_resp = await client.post(f"/api/v1/articles/{article_id}/extract")
            assert extract_resp.status_code == 200
            dto_data = extract_resp.json()
            assert dto_data["id"] == article_id
            assert dto_data["content_status"] == "FULL"
            assert len(dto_data["content_blocks"]) > 3
            assert dto_data["word_count"] > 10
            assert dto_data["checksum"] != ""

            # 3. Verify standalone JSON file exists on disk and is readable without DB
            storage = app.state.article_storage
            loaded_dto = storage.read_article_json(article_id)
            assert loaded_dto is not None
            assert loaded_dto.title == "ESP32-S3 电子纸开发实践"
            assert len(loaded_dto.content_blocks) == len(dto_data["content_blocks"])

            # 4. Fetch via GET /api/v1/articles/{id}
            get_resp = await client.get(f"/api/v1/articles/{article_id}")
            assert get_resp.status_code == 200
            assert get_resp.json()["id"] == article_id

            # 5. Batch process pending endpoint
            batch_resp = await client.post("/api/v1/articles/extract-pending?limit=10")
            assert batch_resp.status_code == 200
            assert "processed" in batch_resp.json()

