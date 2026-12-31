"""Comprehensive Unit and Integration Tests for Media Engine (Phase 5)."""

import io
from pathlib import Path
from PIL import Image
import pytest
import respx
import httpx
from httpx import ASGITransport, AsyncClient
from sqlalchemy import select

from app.core.config import AppConfig
from app.models.article_blocks import ImageBlock, NormalizedArticleDTO, ParagraphBlock
from app.models.entities import Article, Asset
from app.services.feed_service import FeedService
from app.services.image_dither import prepare_and_dither_image, SPECTRA_6_PALETTE_RGB
from app.services.shortlink_service import ShortLinkService
from app.main import create_app


def _create_test_rgb_image_bytes(width: int = 800, height: int = 600) -> bytes:
    """Helper creating a test image with gradient colors."""
    img = Image.new("RGB", (width, height), color=(255, 0, 0))
    # Draw some stripes
    for y in range(height // 2):
        for x in range(width):
            img.putpixel((x, y), (0, 128, 255))
    buf = io.BytesIO()
    img.save(buf, format="JPEG")
    return buf.getvalue()


def _create_test_gif_bytes() -> bytes:
    """Helper creating an animated 2-frame GIF."""
    f1 = Image.new("RGB", (200, 200), (255, 255, 0))
    f2 = Image.new("RGB", (200, 200), (0, 255, 0))
    buf = io.BytesIO()
    f1.save(buf, format="GIF", save_all=True, append_images=[f2], duration=100, loop=0)
    return buf.getvalue()


def test_spectra6_dithering_and_scaling():
    """Verify image is proportionally scaled to 400px and quantized to Spectra 6 colors."""
    raw_bytes = _create_test_rgb_image_bytes(width=800, height=600)

    png_bytes, width, height = prepare_and_dither_image(
        image_bytes=raw_bytes,
        max_width=400,
        max_height=600,
        dither_algorithm="floyd_steinberg",
    )

    assert width == 400
    assert height == 300  # 800x600 scaled proportionally to 400x300

    # Verify output is palette mode P with max 6 distinct color indices
    with Image.open(io.BytesIO(png_bytes)) as out_img:
        assert out_img.mode == "P"
        colors = out_img.getcolors()
        # Should contain at most 6 colors from palette
        assert len(colors) <= 6


def test_gif_first_frame_extraction():
    """Verify animated GIF has its first frame cleanly extracted without animation metadata."""
    gif_bytes = _create_test_gif_bytes()

    png_bytes, width, height = prepare_and_dither_image(
        image_bytes=gif_bytes,
        max_width=400,
        max_height=600,
    )

    with Image.open(io.BytesIO(png_bytes)) as out_img:
        assert not getattr(out_img, "is_animated", False)
        assert out_img.format == "PNG"


@pytest.mark.asyncio
async def test_short_link_and_qr_rendering(tmp_path: Path):
    """Verify short link generation and QR rendering."""
    target_url = "https://example.com/very/long/article/url/that/should/be/shortened?utm=123"

    # Test QR image generation
    qr_png = ShortLinkService.generate_qr_code_bytes(target_url)
    assert len(qr_png) > 100
    with Image.open(io.BytesIO(qr_png)) as img:
        assert img.size[0] > 50


@pytest.mark.asyncio
@respx.mock
async def test_media_pipeline_and_rest_endpoints(tmp_path: Path):
    """Verify article media processing, asset creation, deduplication, and short link jump."""
    db_file = tmp_path / "test_media_app.db"
    config = AppConfig()
    config.storage.database_path = str(db_file)
    config.storage.media_dir = str(tmp_path / "assets")
    config.storage.articles_dir = str(tmp_path / "articles")
    config.server.base_url = "http://test"

    app = create_app(config, enable_scheduler=False)

    async with AsyncClient(transport=ASGITransport(app=app), base_url="http://test") as client:
        async with app.router.lifespan_context(app):
            session_factory = app.state.db_manager.session_factory
            storage = app.state.article_storage

            # Mock remote image
            img_url = "https://cdn.example.com/photo.jpg"
            respx.get(img_url).mock(
                return_value=httpx.Response(200, content=_create_test_rgb_image_bytes(), headers={"content-type": "image/jpeg"})
            )

            # 1. Seed Article with ImageBlock in DB and Disk
            async with session_factory() as session:
                feed = await FeedService.create_feed(session, "https://m.com/rss", "Media Feed")
                article = Article(
                    feed_id=feed.id,
                    guid="media-art-1",
                    original_url="https://m.com/posts/1",
                    title="Media Article",
                    estimated_reading_minutes=5,
                    content_hash="m-hash",
                    status="processed",
                )
                session.add(article)
                await session.commit()
                art_id = article.id

            dto = NormalizedArticleDTO(
                id=art_id,
                feed_id=feed.id,
                title="Media Article",
                canonical_url="https://m.com/posts/1",
                source_name="Media Feed",
                published_at=article.published_at,
                updated_at=article.updated_at,
                content_status="FULL",
                content_blocks=[
                    ParagraphBlock(text="Intro paragraph"),
                    ImageBlock(src=img_url, alt="Test Photo", caption="Photo Caption"),
                ],
                word_count=50,
                estimated_reading_minutes=2,
            )
            storage.write_article_json(dto)

            # 2. Process article media via POST /api/v1/assets/process-article/{id}
            proc_resp = await client.post(f"/api/v1/assets/process-article/{art_id}")
            assert proc_resp.status_code == 200
            proc_data = proc_resp.json()

            # Image Block should now point to local asset: /api/v1/assets/{id}
            img_block = next(
                b for b in proc_data["content_blocks"]
                if b["type"] == "image" and b.get("alt") != "QR Code"
            )
            assert img_block["src"].startswith("/api/v1/assets/")
            asset_id = int(img_block["src"].split("/")[-1])

            # Should also have appended QR Code block at the bottom
            qr_block = next(
                b for b in proc_data["content_blocks"]
                if b["type"] == "image" and b.get("alt") == "QR Code"
            )
            assert qr_block["src"].startswith("/api/v1/assets/")

            # 3. GET /api/v1/assets/{asset_id} -> Stream dithered PNG
            asset_resp = await client.get(f"/api/v1/assets/{asset_id}")
            assert asset_resp.status_code == 200
            assert asset_resp.headers["content-type"] == "image/png"
            assert "ETag" in asset_resp.headers

            # Test 304 Not Modified
            etag = asset_resp.headers["ETag"]
            resp_304 = await client.get(f"/api/v1/assets/{asset_id}", headers={"if-none-match": etag})
            assert resp_304.status_code == 304

            # 4. Asset Deduplication: Reprocessing the same URL should reuse the same asset ID
            async with session_factory() as session:
                reused_asset = await app.state.media_service.get_or_process_image_asset(
                    session=session,
                    article_id=art_id,
                    source_url=img_url,
                )
                assert reused_asset.id == asset_id

            # 5. Short Link Jump: Verify GET /s/{short_code} redirects to original article URL
            async with session_factory() as session:
                from app.models.entities import ShortLink
                stmt = select(ShortLink).where(ShortLink.original_url == "https://m.com/posts/1")
                short_link = (await session.execute(stmt)).scalar_one_or_none()
                assert short_link is not None

            jump_resp = await client.get(f"/s/{short_link.short_code}", follow_redirects=False)
            assert jump_resp.status_code == 302
            assert jump_resp.headers["location"] == "https://m.com/posts/1"

            # 6. Original image proxy endpoint (returns 200 with image bytes)
            orig_resp = await client.get(f"/api/v1/assets/{asset_id}/original")
            assert orig_resp.status_code == 200
            assert orig_resp.headers["content-type"].startswith("image/")
            assert len(orig_resp.content) > 100


def test_output_palette_matches_device_pure_spectra6():
    """Verify every pixel in the output PNG satisfies device-side isPureSpectra6Color (<=16 or >=239)."""
    raw_bytes = _create_test_rgb_image_bytes(width=400, height=300)
    png_bytes, _, _ = prepare_and_dither_image(raw_bytes, max_width=368, max_height=480)

    with Image.open(io.BytesIO(png_bytes)) as out_img:
        rgb = out_img.convert("RGB")
        unique_colors = set(rgb.getdata())
        assert len(unique_colors) <= 6
        for r, g, b in unique_colors:
            for ch in (r, g, b):
                assert ch <= 16 or ch >= 239, f"Non-pure Spectra 6 color {(r, g, b)} would trigger double-dither!"


def test_landscape_auto_rotate_clockwise():
    """Verify wide landscape images rotate 90 deg clockwise to maximize 368x480 display area."""
    raw_bytes = _create_test_rgb_image_bytes(width=1600, height=900)
    png_bytes, width, height = prepare_and_dither_image(
        raw_bytes,
        max_width=368,
        max_height=480,
        auto_rotate_landscape=True,
    )
    assert width == 270
    assert height == 480


def test_grayscale_diagram_routes_to_pure_bw():
    """Verify grayscale/table images use clean B&W Atkinson dithering with zero color speckle."""
    img = Image.new("RGB", (400, 300), (255, 255, 255))
    for y in range(60, 240):
        for x in range(60, 340):
            if (x // 20 + y // 20) % 2 == 0:
                img.putpixel((x, y), (90, 90, 90))
    buf = io.BytesIO()
    img.save(buf, format="PNG")

    png_bytes, _, _ = prepare_and_dither_image(buf.getvalue(), max_width=368, max_height=480)
    with Image.open(io.BytesIO(png_bytes)) as out_img:
        unique_colors = set(out_img.convert("RGB").getdata())
        assert unique_colors.issubset({(0, 0, 0), (255, 255, 255)})


def test_neutral_gray_does_not_turn_green():
    """Verify neutral mid-gray shadows never snap to Green under CIELAB chroma-weighted matching."""
    img = Image.new("RGB", (200, 200), (110, 110, 110))
    buf = io.BytesIO()
    img.save(buf, format="PNG")

    png_bytes, _, _ = prepare_and_dither_image(
        buf.getvalue(),
        max_width=368,
        max_height=480,
        enhance_contrast=False,
    )
    with Image.open(io.BytesIO(png_bytes)) as out_img:
        unique_colors = set(out_img.convert("RGB").get_flattened_data())
        assert (0, 255, 0) not in unique_colors
        assert unique_colors.issubset({(0, 0, 0), (255, 255, 255)})
