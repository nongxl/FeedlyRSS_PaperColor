"""Unit and Integration Tests for Telegram Public Channel & Telegraph Extraction."""

from pathlib import Path
import httpx
import pytest
import respx
from httpx import ASGITransport, AsyncClient
from sqlalchemy import select

from app.adapters.telegram import is_telegram_channel_url, parse_telegram_channel_html
from app.core.config import AppConfig
from app.main import create_app
from app.models.article_blocks import ImageBlock, ParagraphBlock
from app.models.entities import Article
from app.services.article_cleaner import html_to_blocks
from app.services.article_extractor import ArticleExtractor
from app.services.feed_service import FeedService

SAMPLE_TELEGRAM_CHANNEL_HTML = """<!DOCTYPE html>
<html>
<body>
  <div class="tgme_channel_info_header_title">知乎大巴扎</div>
  <div class="tgme_channel_info_description">搬运和备份一些知乎上的内容。</div>

  <div class="tgme_widget_message_wrap">
    <div class="tgme_widget_message tgme_widget_message_service">
      <div class="tgme_widget_message_text">Channel created</div>
    </div>
  </div>

  <div class="tgme_widget_message_wrap">
    <div class="tgme_widget_message" data-post="zhihu_bazaar/23495">
      <div class="tgme_widget_message_text">
        <a href="https://telegra.ph/same-question-1">同题多答测试问题？</a><br><br>
        <a href="https://www.zhihu.com/question/100/answer/1">原文</a>
      </div>
      <a class="tgme_widget_message_link_preview" href="https://telegra.ph/same-question-1">
        <div class="link_preview_title">同题多答测试问题？</div>
      </a>
      <time datetime="2026-12-03T08:59:28+00:00">08:59</time>
    </div>
  </div>

  <div class="tgme_widget_message_wrap">
    <div class="tgme_widget_message" data-post="zhihu_bazaar/23496">
      <div class="tgme_widget_message_text">
        <a href="https://telegra.ph/same-question-2">同题多答测试问题？</a><br><br>
        <a href="https://www.zhihu.com/question/100/answer/2">原文</a>
      </div>
      <a class="tgme_widget_message_link_preview" href="https://telegra.ph/same-question-2">
        <div class="link_preview_title">同题多答测试问题？</div>
      </a>
      <time datetime="2026-12-03T09:00:21+00:00">09:00</time>
    </div>
  </div>

  <div class="tgme_widget_message_wrap">
    <div class="tgme_widget_message" data-post="zhihu_bazaar/23497">
      <div class="tgme_widget_message_text">这是一条没有 telegra.ph 外链的纯消息公告</div>
      <time datetime="2026-12-03T09:10:00Z">09:10</time>
    </div>
  </div>
</body>
</html>
"""

SAMPLE_TELEGRAPH_SHORT_HTML = """<!DOCTYPE html>
<html>
<head><title>同题多答测试问题？ – Telegraph</title></head>
<body>
  <main>
    <article id="_tl_editor" class="tl_article_content">
      <header>
        <h1>同题多答测试问题？</h1>
        <address><a rel="author">灵魂躁动不安</a><time datetime="2026-12-03T08:59:28+0000">December 03, 2026</time></address>
      </header>
      <p>这是一条很短的知乎回答，不足一百五十字节。</p>
      <figure>
        <img src="/file/test_image.jpg" alt="配图" />
        <figcaption>图注说明</figcaption>
      </figure>
    </article>
  </main>
</body>
</html>
"""


def test_is_telegram_channel_url():
    """Verify URL matching for Telegram public channel preview URLs."""
    assert is_telegram_channel_url("https://t.me/s/zhihu_bazaar") is True
    assert is_telegram_channel_url("https://telegram.me/s/zhihu_bazaar/") is True
    assert is_telegram_channel_url("https://t.me/zhihu_bazaar") is False
    assert is_telegram_channel_url("https://t.me/s/") is False
    assert is_telegram_channel_url("https://example.com/s/zhihu_bazaar") is False


def test_parse_telegram_channel_html():
    """Verify channel metadata, telegra.ph priority, GUID uniqueness, and ordering."""
    parsed = parse_telegram_channel_html(
        SAMPLE_TELEGRAM_CHANNEL_HTML,
        "https://t.me/s/zhihu_bazaar",
    )

    assert parsed.title == "知乎大巴扎"
    assert parsed.description == "搬运和备份一些知乎上的内容。"
    assert parsed.site_url == "https://t.me/s/zhihu_bazaar"
    assert len(parsed.entries) == 3

    # Ordered newest first
    assert parsed.entries[0].guid == "tg:zhihu_bazaar/23497"
    assert parsed.entries[0].original_url == "https://t.me/zhihu_bazaar/23497"
    assert "纯消息公告" in parsed.entries[0].title

    # Same title, distinct GUID & distinct telegra.ph URLs
    e1 = parsed.entries[1]
    e2 = parsed.entries[2]
    assert e1.guid == "tg:zhihu_bazaar/23496"
    assert e1.original_url == "https://telegra.ph/same-question-2"
    assert e1.title == "同题多答测试问题？"

    assert e2.guid == "tg:zhihu_bazaar/23495"
    assert e2.original_url == "https://telegra.ph/same-question-1"
    assert e2.title == "同题多答测试问题？"


@pytest.mark.asyncio
@respx.mock
async def test_feed_service_refreshes_telegram_channel(tmp_path: Path):
    """Verify FeedService routes t.me/s/ feeds, updates title, and deduplicates on re-fetch."""
    db_file = tmp_path / "test_tg.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)
    config.proxy.default.enabled = False

    app = create_app(config, enable_scheduler=False)
    channel_url = "https://t.me/s/zhihu_bazaar"

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            session_factory = app.state.db_manager.session_factory
            fetcher = app.state.fetcher

            respx.get(channel_url).mock(
                return_value=httpx.Response(200, text=SAMPLE_TELEGRAM_CHANNEL_HTML)
            )

            async with session_factory() as session:
                feed = await FeedService.create_feed(
                    session=session,
                    url=channel_url,
                    title=channel_url,
                )
                feed_id = feed.id

            async with session_factory() as session:
                res1 = await FeedService.refresh_single_feed(session, feed_id, fetcher)
                assert res1["status"] == "updated"
                assert res1["new_articles"] == 3

                updated_feed = await FeedService.get_feed(session, feed_id)
                assert updated_feed.title == "知乎大巴扎"

                articles = list(
                    (await session.execute(select(Article).where(Article.feed_id == feed_id)))
                    .scalars()
                    .all()
                )
                assert len(articles) == 3

            # Second fetch with same HTML should not insert duplicates
            async with session_factory() as session:
                res2 = await FeedService.refresh_single_feed(session, feed_id, fetcher)
                assert res2["status"] == "updated"
                assert res2["new_articles"] == 0


@pytest.mark.asyncio
@respx.mock
async def test_telegraph_article_extraction_and_blocks():
    """Verify Telegraph extraction handles short answers, author, and relative image URLs."""
    config = AppConfig()
    config.proxy.default.enabled = False
    extractor = ArticleExtractor(config)

    tg_url = "https://telegra.ph/same-question-1"
    respx.get(tg_url).mock(
        return_value=httpx.Response(200, text=SAMPLE_TELEGRAPH_SHORT_HTML)
    )

    result = await extractor.extract(url=tg_url)
    assert result.content_status == "FULL"
    assert result.title == "同题多答测试问题？"
    assert result.author == "灵魂躁动不安"
    assert result.html_content is not None
    assert "灵魂躁动不安" not in result.html_content
    assert "https://telegra.ph/file/test_image.jpg" in result.html_content

    blocks = html_to_blocks(result.html_content)
    assert any(isinstance(b, ParagraphBlock) and "不足一百五十字节" in b.text for b in blocks)
    img_blocks = [b for b in blocks if isinstance(b, ImageBlock)]
    assert len(img_blocks) == 1
    assert img_blocks[0].src == "https://telegra.ph/file/test_image.jpg"
