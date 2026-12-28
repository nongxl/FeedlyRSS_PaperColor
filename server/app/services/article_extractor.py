"""Article Full-Text Extraction Pipeline with Fallback and Restriction Detection."""

from __future__ import annotations

import logging
import re
from typing import Optional, Tuple
from urllib.parse import urljoin, urlparse
from bs4 import BeautifulSoup
import httpx
from readability import Document
from app.adapters.proxy import resolve_proxy_for_url
from app.core.config import AppConfig

logger = logging.getLogger("paperfeed.extractor")

RESTRICTION_PATTERNS = [
    re.compile(r"paywall", re.IGNORECASE),
    re.compile(r"subscribe to (continue|read|unlock)", re.IGNORECASE),
    re.compile(r"sign in to (continue|read|view)", re.IGNORECASE),
    re.compile(r"log in to (continue|read|access)", re.IGNORECASE),
    re.compile(r"exclusive content for members", re.IGNORECASE),
    re.compile(r"this article is for subscribers only", re.IGNORECASE),
]

TELEGRAPH_HOSTS = {"telegra.ph", "www.telegra.ph", "graph.org", "www.graph.org"}


def is_telegraph_url(url: str) -> bool:
    """Return True if URL points to a Telegraph (telegra.ph / graph.org) article."""
    if not url:
        return False
    hostname = (urlparse(url.strip()).hostname or "").lower()
    return hostname in TELEGRAPH_HOSTS


def _absolutize_image_urls(html_fragment: str, base_url: str) -> str:
    """Resolve relative <img src> attributes against base_url."""
    if not html_fragment or not base_url:
        return html_fragment
    soup = BeautifulSoup(html_fragment, "html.parser")
    changed = False
    for img in soup.find_all("img"):
        src = img.get("src")
        if src:
            stripped = src.strip()
            if stripped and not stripped.startswith(("http://", "https://", "data:")):
                img["src"] = urljoin(base_url, stripped)
                changed = True
    return str(soup) if changed else html_fragment


def _extract_telegraph_author(soup: BeautifulSoup) -> Optional[str]:
    address = soup.select_one("header address")
    if address is None:
        return None
    author_link = address.select_one("a")
    if author_link is not None:
        text = author_link.get_text(" ", strip=True)
        if text:
            return text
    address_copy = BeautifulSoup(str(address), "html.parser")
    for time_el in address_copy.find_all("time"):
        time_el.decompose()
    raw_author = address_copy.get_text(" ", strip=True).strip(" •|,-–—")
    return raw_author or None


def _extract_telegraph_content(html_text: str, base_url: str) -> Optional["ExtractionResult"]:
    """Extract clean article body, title, and author from Telegraph HTML."""
    soup = BeautifulSoup(html_text, "html.parser")
    article_el = soup.select_one("article#_tl_editor") or soup.select_one("article")
    if article_el is None:
        return None

    h1 = soup.select_one("header h1") or article_el.select_one("h1")
    title = h1.get_text(" ", strip=True) if h1 is not None else None
    if title == "":
        title = None
    author = _extract_telegraph_author(soup)

    # Remove header / title / author / aside inside article so they do not duplicate in body
    for selector in ("header", "h1", "address", "aside"):
        for tag in article_el.select(selector):
            tag.decompose()

    # Resolve relative image URLs (e.g. /file/xxxx.jpg)
    for img in article_el.find_all("img"):
        src = img.get("src")
        if src:
            stripped = src.strip()
            if stripped and not stripped.startswith(("http://", "https://", "data:")):
                img["src"] = urljoin(base_url, stripped)

    has_text = bool(article_el.get_text(strip=True))
    has_img = article_el.find("img") is not None
    if not has_text and not has_img:
        return None

    return ExtractionResult(
        html_content=str(article_el),
        content_status="FULL",
        title=title,
        author=author,
    )


class ExtractionResult:
    def __init__(
        self,
        html_content: Optional[str],
        content_status: str,  # FULL, SUMMARY, RESTRICTED, FAILED
        title: Optional[str] = None,
        author: Optional[str] = None,
        error: Optional[str] = None,
    ):
        self.html_content = html_content
        self.content_status = content_status
        self.title = title
        self.author = author
        self.error = error


class ArticleExtractor:
    """Extracts article content following Phase 3 priority pipeline."""

    def __init__(self, config: AppConfig):
        self.config = config
        self.timeout = config.feed_engine.request_timeout_seconds
        self.user_agent = config.feed_engine.user_agent

    def is_restricted_content(self, html_text: str) -> bool:
        """Detect paywalls, login walls, or subscription gates without attempting bypass."""
        for pattern in RESTRICTION_PATTERNS:
            if pattern.search(html_text):
                return True
        return False

    async def fetch_webpage_html(
        self,
        url: str,
        proxy_policy: str = "default",
        custom_proxy_url: Optional[str] = None,
    ) -> Tuple[Optional[str], Optional[int], Optional[str]]:
        """Fetch remote article HTML using outbound proxy and user agent."""
        proxy_url = resolve_proxy_for_url(
            target_url=url,
            proxy_policy=proxy_policy,
            custom_proxy_url=custom_proxy_url,
            config=self.config,
        )
        headers = {"User-Agent": self.user_agent}

        try:
            async with httpx.AsyncClient(
                proxy=proxy_url,
                timeout=httpx.Timeout(self.timeout, connect=10.0),
                follow_redirects=True,
            ) as client:
                resp = await client.get(url, headers=headers)
                return resp.text, resp.status_code, None
        except httpx.HTTPStatusError as e:
            return None, e.response.status_code, str(e)
        except Exception as e:
            return None, None, str(e)

    async def extract(
        self,
        url: str,
        rss_full_html: Optional[str] = None,
        rss_summary: Optional[str] = None,
        proxy_policy: str = "default",
        custom_proxy_url: Optional[str] = None,
    ) -> ExtractionResult:
        """Extract article content according to priority rules:

        1. RSS/Atom built-in full content.
        2. Webpage Readability extraction.
        3. Fallback to RSS summary.
        """
        # Priority 1: RSS / Atom自带全文
        if rss_full_html and len(rss_full_html.strip()) > 300:
            if not self.is_restricted_content(rss_full_html):
                return ExtractionResult(
                    html_content=rss_full_html,
                    content_status="FULL",
                )

        # Priority 2: 原始文章网页 Readability 提取
        if url and url.startswith(("http://", "https://")):
            html_text, status_code, err = await self.fetch_webpage_html(
                url=url,
                proxy_policy=proxy_policy,
                custom_proxy_url=custom_proxy_url,
            )

            # Check HTTP access restrictions
            if status_code in (401, 403, 402):
                logger.info("Access restricted (HTTP %s) for %s. Falling back to summary.", status_code, url)
                return ExtractionResult(
                    html_content=rss_summary or "",
                    content_status="RESTRICTED",
                    error=f"HTTP {status_code} Access Restricted",
                )

            if html_text:
                if self.is_restricted_content(html_text):
                    logger.info("Paywall or login wall detected for %s. Marking RESTRICTED.", url)
                    return ExtractionResult(
                        html_content=rss_summary or "",
                        content_status="RESTRICTED",
                    )

                if is_telegraph_url(url):
                    tg_result = _extract_telegraph_content(html_text, url)
                    if tg_result is not None:
                        return tg_result

                try:
                    doc = Document(html_text)
                    cleaned_article_html = doc.summary()
                    doc_title = doc.short_title()

                    # Ensure readability extracted non-trivial content
                    if cleaned_article_html and len(cleaned_article_html.strip()) > 150:
                        cleaned_article_html = _absolutize_image_urls(cleaned_article_html, url)
                        return ExtractionResult(
                            html_content=cleaned_article_html,
                            content_status="FULL",
                            title=doc_title,
                        )
                except Exception as e:
                    logger.warning("Readability extraction failed for %s: %s", url, e)

        # Priority 4: RSS 摘要降级
        if rss_summary and rss_summary.strip():
            return ExtractionResult(
                html_content=rss_summary,
                content_status="SUMMARY",
            )

        # Complete Failure
        return ExtractionResult(
            html_content=None,
            content_status="FAILED",
            error="No usable full content or summary available.",
        )

