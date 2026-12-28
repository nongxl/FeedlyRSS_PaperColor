"""Telegram Public Channel (t.me/s/<channel>) HTML Parser."""

from __future__ import annotations

from datetime import datetime, timezone
from typing import List, Optional
from urllib.parse import urlparse

from bs4 import BeautifulSoup, Tag

from app.adapters.parser import ParsedEntryDTO, ParsedFeedDTO

TELEGRAM_HOSTS = {"t.me", "www.t.me", "telegram.me", "www.telegram.me"}
TELEGRAPH_HOSTS = {"telegra.ph", "www.telegra.ph", "graph.org", "www.graph.org"}


def is_telegram_channel_url(url: str) -> bool:
    """Return True if URL points to a Telegram public channel web preview (/s/<channel>)."""
    if not url:
        return False
    parsed = urlparse(url.strip())
    if parsed.scheme not in ("http", "https"):
        return False
    hostname = (parsed.hostname or "").lower()
    if hostname not in TELEGRAM_HOSTS:
        return False
    segments = [seg for seg in parsed.path.strip("/").split("/") if seg]
    return len(segments) >= 2 and segments[0] == "s" and bool(segments[1])


def _extract_channel_slug(url: str) -> str:
    parsed = urlparse(url.strip())
    segments = [seg for seg in parsed.path.strip("/").split("/") if seg]
    if len(segments) >= 2 and segments[0] == "s":
        return segments[1]
    return "Telegram Channel"


def _is_telegraph_link(url: str) -> bool:
    parsed = urlparse(url.strip())
    hostname = (parsed.hostname or "").lower()
    return hostname in TELEGRAPH_HOSTS and parsed.path not in ("", "/")


def _is_telegram_link(url: str) -> bool:
    parsed = urlparse(url.strip())
    hostname = (parsed.hostname or "").lower()
    return hostname in TELEGRAM_HOSTS


def _parse_iso_datetime(dt_str: Optional[str]) -> datetime:
    if dt_str:
        try:
            normalized = dt_str.strip()
            if normalized.endswith("Z"):
                normalized = normalized[:-1] + "+00:00"
            dt = datetime.fromisoformat(normalized)
            if dt.tzinfo is None:
                dt = dt.replace(tzinfo=timezone.utc)
            return dt.astimezone(timezone.utc)
        except Exception:
            pass
    return datetime.now(timezone.utc)


def _truncate_title(text: str, limit: int = 200) -> str:
    cleaned = " ".join(text.split())
    if len(cleaned) <= limit:
        return cleaned
    return cleaned[: limit - 1].rstrip() + "…"


def _looks_like_url(text: str) -> bool:
    lowered = text.strip().lower()
    return lowered.startswith(("http://", "https://"))


def _extract_message_title(
    message_el: Tag,
    text_el: Optional[Tag],
    data_post: str,
) -> str:
    # 1. Prefer anchor text pointing to telegra.ph / graph.org inside message text
    if text_el is not None:
        for anchor in text_el.select("a[href]"):
            href = (anchor.get("href") or "").strip()
            if _is_telegraph_link(href):
                anchor_text = anchor.get_text(" ", strip=True)
                if anchor_text and not _looks_like_url(anchor_text):
                    return _truncate_title(anchor_text)

        # 2. Fallback to first non-empty line in message text (stripping trailing "原文")
        raw_lines = [line.strip() for line in text_el.get_text("\n", strip=True).splitlines()]
        lines = [line for line in raw_lines if line and line != "原文"]
        if lines:
            first_line = lines[0]
            if first_line.endswith(" 原文"):
                first_line = first_line[: -len(" 原文")].strip()
            if first_line:
                return _truncate_title(first_line)

    # 3. Fallback to link preview title
    preview_title = message_el.select_one(".tgme_widget_message_link_preview .link_preview_title")
    if preview_title is not None:
        title_text = preview_title.get_text(" ", strip=True)
        if title_text:
            return _truncate_title(title_text)

    # 4. Final fallback to post identifier
    return data_post


def parse_telegram_channel_html(html_text: str, channel_url: str) -> ParsedFeedDTO:
    """Parse Telegram public channel preview HTML (t.me/s/<channel>) into ParsedFeedDTO."""
    soup = BeautifulSoup(html_text or "", "html.parser")

    title_el = soup.select_one(".tgme_channel_info_header_title")
    feed_title = (
        title_el.get_text(" ", strip=True)
        if title_el is not None and title_el.get_text(strip=True)
        else _extract_channel_slug(channel_url)
    )

    desc_el = soup.select_one(".tgme_channel_info_description")
    description = desc_el.get_text(" ", strip=True) if desc_el is not None else None
    if description == "":
        description = None

    entries: List[ParsedEntryDTO] = []

    for message_el in soup.select(".tgme_widget_message"):
        classes = message_el.get("class") or []
        if "tgme_widget_message_service" in classes:
            continue

        data_post_raw = message_el.get("data-post")
        if not data_post_raw or not str(data_post_raw).strip():
            continue
        data_post = str(data_post_raw).strip()

        time_el = message_el.select_one("time[datetime]")
        published_at = _parse_iso_datetime(time_el.get("datetime") if time_el is not None else None)

        text_el = message_el.select_one(".tgme_widget_message_text")

        # Collect http(s) links from message text and link preview, preserving order
        collected_links: List[str] = []
        seen_links = set()

        def _add_link(href: Optional[str]) -> None:
            if not href:
                return
            cleaned = href.strip()
            if not cleaned.startswith(("http://", "https://")):
                return
            if cleaned not in seen_links:
                seen_links.add(cleaned)
                collected_links.append(cleaned)

        if text_el is not None:
            for anchor in text_el.select("a[href]"):
                _add_link(anchor.get("href"))

        preview_anchor = message_el.select_one("a.tgme_widget_message_link_preview[href]")
        if preview_anchor is not None:
            _add_link(preview_anchor.get("href"))

        # Select original_url with priority: telegra.ph/graph.org -> external -> t.me post
        original_url = next((u for u in collected_links if _is_telegraph_link(u)), None)
        if not original_url:
            original_url = next((u for u in collected_links if not _is_telegram_link(u)), None)
        if not original_url:
            original_url = f"https://t.me/{data_post}"

        title = _extract_message_title(message_el, text_el, data_post)
        summary_text = text_el.get_text("\n", strip=True) if text_el is not None else ""
        summary = summary_text if summary_text else None

        entries.append(
            ParsedEntryDTO(
                guid=f"tg:{data_post}",
                original_url=original_url,
                title=title,
                author=None,
                summary=summary,
                published_at=published_at,
                enclosure_url=None,
            )
        )

    # Return newest first to match standard RSS ordering
    entries.sort(key=lambda item: item.published_at, reverse=True)

    return ParsedFeedDTO(
        title=feed_title,
        site_url=channel_url.strip(),
        description=description,
        entries=entries,
    )
