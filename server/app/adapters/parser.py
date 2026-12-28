"""RSS 2.0 / Atom Content Parser and Normalizer."""

from __future__ import annotations

import hashlib
from datetime import datetime, timezone
import time
from typing import List, Optional
import feedparser
from pydantic import BaseModel


class ParsedEntryDTO(BaseModel):
    guid: str
    original_url: str
    title: str
    author: Optional[str] = None
    summary: Optional[str] = None
    published_at: datetime
    enclosure_url: Optional[str] = None


class ParsedFeedDTO(BaseModel):
    title: str
    site_url: Optional[str] = None
    description: Optional[str] = None
    entries: List[ParsedEntryDTO]


def _generate_stable_guid(link: str, title: str) -> str:
    """Generate deterministic SHA256 GUID when feed entry lacks an explicit GUID/id."""
    raw = f"{link.strip()}|{title.strip()}".encode("utf-8")
    return f"urn:hash:{hashlib.sha256(raw).hexdigest()}"


def _parse_published_date(entry: feedparser.util.FeedParserDict) -> datetime:
    """Parse published or updated date to timezone-aware UTC datetime."""
    time_struct = entry.get("published_parsed") or entry.get("updated_parsed")
    if time_struct:
        try:
            timestamp = time.mktime(time_struct)
            return datetime.fromtimestamp(timestamp, tz=timezone.utc)
        except Exception:
            pass
    return datetime.now(timezone.utc)


def parse_feed_content(xml_text: str | bytes) -> ParsedFeedDTO:
    """Parse RSS 2.0 or Atom XML content using feedparser."""
    parsed = feedparser.parse(xml_text)

    feed_meta = parsed.get("feed", {})
    feed_title = feed_meta.get("title") or "Untitled Feed"
    site_url = feed_meta.get("link")
    description = feed_meta.get("subtitle") or feed_meta.get("description")

    entries: List[ParsedEntryDTO] = []
    for entry in parsed.get("entries", []):
        title = entry.get("title") or "Untitled Article"
        link = entry.get("link") or ""

        # GUID determination
        guid = entry.get("id") or entry.get("guid")
        if not guid or not guid.strip():
            guid = _generate_stable_guid(link, title)
        else:
            guid = guid.strip()

        # Author extraction
        author = entry.get("author")
        if not author and "authors" in entry and entry["authors"]:
            author = entry["authors"][0].get("name")

        # Summary / description extraction
        summary = entry.get("summary") or entry.get("description")

        # Enclosure extraction (podcasts / featured images in RSS enclosure)
        enclosure_url = None
        for enc in entry.get("enclosures", []):
            if enc.get("href"):
                enclosure_url = enc.get("href")
                break

        published_at = _parse_published_date(entry)

        entries.append(
            ParsedEntryDTO(
                guid=guid,
                original_url=link.strip(),
                title=title.strip(),
                author=author.strip() if author else None,
                summary=summary.strip() if summary else None,
                published_at=published_at,
                enclosure_url=enclosure_url,
            )
        )

    return ParsedFeedDTO(
        title=feed_title.strip(),
        site_url=site_url.strip() if site_url else None,
        description=description.strip() if description else None,
        entries=entries,
    )

