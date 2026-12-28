"""Short Link Generation and QR Code Rendering Service."""

from __future__ import annotations

import io
import secrets
from typing import Tuple
import qrcode
from qrcode.constants import ERROR_CORRECT_M
from sqlalchemy import select
from sqlalchemy.ext.asyncio import AsyncSession
from app.models.entities import ShortLink


class ShortLinkService:
    """Manages short redirection codes and article QR codes."""

    @staticmethod
    def generate_random_code(length: int = 6) -> str:
        """Generate a compact URL-safe slug."""
        return secrets.token_urlsafe(6)[:length]

    @staticmethod
    async def get_or_create_short_link(
        session: AsyncSession,
        original_url: str,
    ) -> ShortLink:
        """Retrieve existing short code for URL or create a new one."""
        stmt = select(ShortLink).where(ShortLink.original_url == original_url)
        existing = (await session.execute(stmt)).scalar_one_or_none()
        if existing:
            return existing

        # Generate unique code
        for _ in range(10):
            code = ShortLinkService.generate_random_code()
            check_stmt = select(ShortLink).where(ShortLink.short_code == code)
            if not (await session.execute(check_stmt)).scalar_one_or_none():
                break
        else:
            code = secrets.token_hex(4)

        short_link = ShortLink(
            short_code=code,
            original_url=original_url,
        )
        session.add(short_link)
        await session.commit()
        await session.refresh(short_link)
        return short_link

    @staticmethod
    def generate_qr_code_bytes(target_url: str, box_size: int = 4, border: int = 1) -> bytes:
        """Render a clean QR code image as PNG bytes."""
        qr = qrcode.QRCode(
            version=None,
            error_correction=ERROR_CORRECT_M,
            box_size=box_size,
            border=border,
        )
        qr.add_data(target_url)
        qr.make(fit=True)

        img = qr.make_image(fill_color="black", back_color="white")
        out_buf = io.BytesIO()
        img.save(out_buf, format="PNG")
        return out_buf.getvalue()

