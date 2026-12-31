"""Media Ingestion, Spectra 6 Conversion, and Asset Lifecycle Management."""

from __future__ import annotations

import asyncio
import hashlib
import logging
from pathlib import Path
from typing import Dict, List, Optional, Tuple
import httpx
from sqlalchemy import select
from sqlalchemy.ext.asyncio import AsyncSession

from app.adapters.proxy import resolve_proxy_for_url
from app.core.config import AppConfig
from app.models.article_blocks import (
    ContentBlock,
    ExternalMediaBlock,
    ImageBlock,
    NormalizedArticleDTO,
)
from app.models.entities import Article, Asset
from app.services.image_dither import prepare_and_dither_image
from app.services.shortlink_service import ShortLinkService
from app.storage.article_storage import ArticleStorage

logger = logging.getLogger("paperfeed.media_service")


class MediaService:
    """Manages downloading, Spectra 6 color dithering, and article media enrichment."""

    def __init__(self, config: AppConfig, article_storage: ArticleStorage):
        self.config = config
        self.article_storage = article_storage
        self.assets_dir = Path(config.storage.media_dir)
        self.assets_dir.mkdir(parents=True, exist_ok=True)
        self.timeout = config.feed_engine.request_timeout_seconds
        self.user_agent = config.feed_engine.user_agent

    async def download_image_bytes(
        self,
        url: str,
        proxy_policy: str = "default",
        custom_proxy_url: Optional[str] = None,
    ) -> Optional[bytes]:
        """Download remote image bytes safely with Referer, proxy, and direct fallback."""
        if not url or not url.startswith(("http://", "https://")):
            return None

        from urllib.parse import urlparse
        parsed = urlparse(url)
        origin_referer = f"{parsed.scheme}://{parsed.netloc}/"

        proxy_url = resolve_proxy_for_url(
            target_url=url,
            proxy_policy=proxy_policy,
            custom_proxy_url=custom_proxy_url,
            config=self.config,
        )
        headers = {
            "User-Agent": (
                "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/128.0.0.0 Safari/537.36"
            ),
            "Accept": "image/avif,image/webp,image/apng,image/*,*/*;q=0.8",
            "Referer": origin_referer,
        }

        # Try configured proxy first (if any), then fallback to direct connection for domestic CDNs
        candidates = [proxy_url] if proxy_url is None else [proxy_url, None]
        for cand_proxy in candidates:
            try:
                async with httpx.AsyncClient(
                    proxy=cand_proxy,
                    timeout=httpx.Timeout(min(self.timeout, 15.0), connect=8.0),
                    follow_redirects=True,
                ) as client:
                    resp = await client.get(url, headers=headers)
                    if resp.status_code == 200:
                        content_type = resp.headers.get("content-type", "").lower()
                        if ("image" in content_type or len(resp.content) > 100) and "svg" not in content_type:
                            return resp.content
                    logger.debug("Image download returned status %s for %s (proxy=%s)", resp.status_code, url, cand_proxy)
            except Exception as e:
                logger.debug("Failed downloading image %s (proxy=%s): %s", url, cand_proxy, e)

        logger.warning("Exhausted image download attempts for %s", url)
        return None

    async def get_or_process_image_asset(
        self,
        session: AsyncSession,
        article_id: int,
        source_url: str,
        asset_type: str = "inline_image",
        proxy_policy: str = "default",
        custom_proxy_url: Optional[str] = None,
    ) -> Optional[Asset]:
        """Fetch remote image, convert to Spectra 6 dithered PNG, and link asset to article."""
        if not source_url:
            return None

        # 0. If already transformed into local /api/v1/assets/{id}, look up directly
        if "/assets/" in source_url and not source_url.startswith(("http://", "https://")):
            try:
                tail = source_url.split("/assets/")[1].split("/")[0].split("?")[0]
                existing_by_id = await session.get(Asset, int(tail))
                if existing_by_id and Path(existing_by_id.local_path).exists():
                    return existing_by_id
            except Exception:
                pass
            return None

        # 1. Check if this article already has an Asset row for source_url
        stmt_own = select(Asset).where(
            Asset.article_id == article_id,
            Asset.original_url == source_url,
        ).limit(1)
        existing_own = (await session.execute(stmt_own)).scalars().first()
        if existing_own and Path(existing_own.local_path).exists():
            return existing_own

        # 2. Check if another article already downloaded & dithered this URL; if so, clone DB link for this article
        stmt_any = select(Asset).where(Asset.original_url == source_url).limit(1)
        existing_any = (await session.execute(stmt_any)).scalars().first()
        if existing_any and Path(existing_any.local_path).exists():
            cloned = Asset(
                article_id=article_id,
                asset_type=asset_type,
                original_url=source_url,
                local_path=existing_any.local_path,
                mime_type=existing_any.mime_type,
                byte_size=existing_any.byte_size,
                sha256=existing_any.sha256,
                width=existing_any.width,
                height=existing_any.height,
            )
            session.add(cloned)
            await session.commit()
            await session.refresh(cloned)
            return cloned

        raw_bytes = await self.download_image_bytes(
            url=source_url,
            proxy_policy=proxy_policy,
            custom_proxy_url=custom_proxy_url,
        )
        if not raw_bytes:
            return None

        try:
            dithered_png, width, height = await asyncio.to_thread(
                prepare_and_dither_image,
                image_bytes=raw_bytes,
                max_width=min(368, self.config.media_engine.target_display.width),
                max_height=min(480, self.config.media_engine.target_display.height),
                dither_algorithm=self.config.media_engine.target_display.dither_algorithm,
                auto_rotate_landscape=True,
            )
        except Exception as e:
            logger.error("Spectra 6 dithering failed for %s: %s", source_url, e)
            return None

        sha256 = hashlib.sha256(dithered_png).hexdigest()
        filename = f"{sha256[:16]}.png"
        file_path = self.assets_dir / filename

        if not file_path.exists():
            file_path.write_bytes(dithered_png)

        try:
            relative_path = str(file_path.relative_to(Path(".").resolve())).replace("\\", "/")
        except ValueError:
            relative_path = str(file_path).replace("\\", "/")

        asset = Asset(
            article_id=article_id,
            asset_type=asset_type,
            original_url=source_url,
            local_path=relative_path,
            mime_type="image/png",
            byte_size=len(dithered_png),
            sha256=sha256,
            width=width,
            height=height,
        )
        session.add(asset)
        await session.commit()
        await session.refresh(asset)
        return asset

    async def generate_article_qr_asset(
        self,
        session: AsyncSession,
        article: Article,
    ) -> Asset:
        """Create or reuse short link and generate a Spectra 6 QR code asset."""
        short_link = await ShortLinkService.get_or_create_short_link(session, article.original_url)
        redirect_url = f"{self.config.server.base_url}/s/{short_link.short_code}"

        # Generate QR PNG bytes in threadpool
        qr_bytes = await asyncio.to_thread(ShortLinkService.generate_qr_code_bytes, redirect_url)
        dithered_qr, width, height = await asyncio.to_thread(
            prepare_and_dither_image,
            image_bytes=qr_bytes,
            max_width=160,
            max_height=160,
            enhance_contrast=False,
        )

        sha256 = hashlib.sha256(dithered_qr).hexdigest()
        filename = f"qr_{sha256[:16]}.png"
        file_path = self.assets_dir / filename

        if not file_path.exists():
            file_path.write_bytes(dithered_qr)

        try:
            relative_path = str(file_path.relative_to(Path(".").resolve())).replace("\\", "/")
        except ValueError:
            relative_path = str(file_path).replace("\\", "/")

        # Check existing QR asset
        stmt = select(Asset).where(
            Asset.article_id == article.id,
            Asset.asset_type == "qr_code",
        )
        existing = (await session.execute(stmt)).scalars().first()
        if existing:
            return existing

        asset = Asset(
            article_id=article.id,
            asset_type="qr_code",
            original_url=redirect_url,
            local_path=relative_path,
            mime_type="image/png",
            byte_size=len(dithered_qr),
            sha256=sha256,
            width=width,
            height=height,
        )
        session.add(asset)
        await session.commit()
        await session.refresh(asset)
        return asset

    async def _download_and_dither_to_disk(
        self,
        source_url: str,
        proxy_policy: str = "default",
        custom_proxy_url: Optional[str] = None,
    ) -> Optional[Dict]:
        """Download image and run Spectra 6 dithering in threadpool without touching DB session."""
        raw_bytes = await self.download_image_bytes(
            url=source_url,
            proxy_policy=proxy_policy,
            custom_proxy_url=custom_proxy_url,
        )
        if not raw_bytes:
            return None

        try:
            dithered_png, width, height = await asyncio.to_thread(
                prepare_and_dither_image,
                image_bytes=raw_bytes,
                max_width=min(368, self.config.media_engine.target_display.width),
                max_height=min(480, self.config.media_engine.target_display.height),
                dither_algorithm=self.config.media_engine.target_display.dither_algorithm,
                auto_rotate_landscape=True,
            )
        except Exception as e:
            logger.error("Spectra 6 dithering failed for %s: %s", source_url, e)
            return None

        sha256 = hashlib.sha256(dithered_png).hexdigest()
        filename = f"{sha256[:16]}.png"
        file_path = self.assets_dir / filename
        if not file_path.exists():
            file_path.write_bytes(dithered_png)

        try:
            relative_path = str(file_path.relative_to(Path(".").resolve())).replace("\\", "/")
        except ValueError:
            relative_path = str(file_path).replace("\\", "/")

        return {
            "source_url": source_url,
            "local_path": relative_path,
            "byte_size": len(dithered_png),
            "sha256": sha256,
            "width": width,
            "height": height,
        }

    async def process_article_media(
        self,
        session: AsyncSession,
        article_id: int,
    ) -> NormalizedArticleDTO:
        """Process all images in an article concurrently, generate QR code, and update JSON document."""
        article = await session.get(Article, article_id)
        if not article:
            raise ValueError(f"Article {article_id} not found.")

        dto = self.article_storage.read_article_json(article_id)
        if not dto:
            raise ValueError(f"Article document {article_id}.json not found on disk.")

        # Pre-fetch and dither uncached remote images concurrently
        remote_urls: List[str] = []
        seen_urls = set()
        for block in dto.content_blocks:
            if isinstance(block, ImageBlock) and block.src.startswith(("http://", "https://")):
                if block.src not in seen_urls:
                    seen_urls.add(block.src)
                    remote_urls.append(block.src)

        uncached_urls: List[str] = []
        for url in remote_urls:
            stmt_any = select(Asset).where(Asset.original_url == url).limit(1)
            existing_any = (await session.execute(stmt_any)).scalars().first()
            if not (existing_any and Path(existing_any.local_path).exists()):
                uncached_urls.append(url)

        prepared_map: Dict[str, Dict] = {}
        if uncached_urls:
            max_dl = max(1, self.config.media_engine.max_concurrent_downloads)
            dl_sem = asyncio.Semaphore(max_dl)

            async def _worker(u: str):
                async with dl_sem:
                    return await self._download_and_dither_to_disk(u)

            results = await asyncio.gather(*[_worker(u) for u in uncached_urls], return_exceptions=True)
            for res in results:
                if isinstance(res, dict) and res.get("source_url"):
                    prepared_map[res["source_url"]] = res

        # Process each ImageBlock
        updated_blocks: List[ContentBlock] = []
        for block in dto.content_blocks:
            if isinstance(block, ImageBlock):
                prep = prepared_map.get(block.src)
                if prep is not None:
                    asset = Asset(
                        article_id=article.id,
                        asset_type="inline_image",
                        original_url=block.src,
                        local_path=prep["local_path"],
                        mime_type="image/png",
                        byte_size=prep["byte_size"],
                        sha256=prep["sha256"],
                        width=prep["width"],
                        height=prep["height"],
                    )
                    session.add(asset)
                    await session.commit()
                    await session.refresh(asset)
                else:
                    asset = await self.get_or_process_image_asset(
                        session=session,
                        article_id=article.id,
                        source_url=block.src,
                        asset_type="inline_image",
                    )
                if asset:
                    # Update image block with processed asset info
                    updated_blocks.append(
                        ImageBlock(
                            src=f"/api/v1/assets/{asset.id}",
                            alt=block.alt,
                            caption=block.caption,
                        )
                    )
                else:
                    # Keep original block on failure (graceful degradation)
                    updated_blocks.append(block)
            elif isinstance(block, ExternalMediaBlock):
                # Video block: ensure short link QR is available
                short_link = await ShortLinkService.get_or_create_short_link(session, block.url)
                updated_blocks.append(
                    ExternalMediaBlock(
                        media_type=block.media_type,
                        url=f"{self.config.server.base_url}/s/{short_link.short_code}",
                        title=block.title or "外部视频资源 (扫码播放)",
                    )
                )
            else:
                updated_blocks.append(block)

        # Append Article Original URL QR Code at the bottom if enabled
        if self.config.media_engine.generate_qr_code:
            qr_asset = await self.generate_article_qr_asset(session, article)
            has_qr = any(
                isinstance(b, ImageBlock)
                and "/assets/" in b.src
                and "QR" in (b.caption or "")
                for b in updated_blocks
            )
            if not has_qr:
                updated_blocks.append(
                    ImageBlock(
                        src=f"/api/v1/assets/{qr_asset.id}",
                        alt="QR Code",
                        caption="QR Code - Scan to read original",
                    )
                )

        dto.content_blocks = updated_blocks

        # Recompute deterministic content_hash to signal changes to device sync
        import hashlib
        content_seed = "".join([getattr(b, "text", "") or getattr(b, "src", "") for b in updated_blocks])
        new_hash = hashlib.sha256((dto.title + content_seed).encode("utf-8")).hexdigest()
        article.content_hash = new_hash
        dto.checksum = new_hash
        await session.commit()

        self.article_storage.write_article_json(dto)
        return dto
