"""Reliable Outbound Feed Fetcher with ETag, Proxy, and Exponential Backoff."""

from __future__ import annotations

import asyncio
import logging
from typing import Optional
import httpx
from pydantic import BaseModel
from app.core.config import AppConfig
from app.adapters.proxy import resolve_proxy_for_url

logger = logging.getLogger("paperfeed.fetcher")


class FetchResponse(BaseModel):
    is_modified: bool
    status_code: int
    content: Optional[str] = None
    etag: Optional[str] = None
    last_modified: Optional[str] = None
    error_message: Optional[str] = None


class FeedFetcher:
    """Handles HTTP requests to remote feeds with proxies and conditional caching."""

    def __init__(self, config: AppConfig):
        self.config = config
        self.timeout = config.feed_engine.request_timeout_seconds
        self.user_agent = config.feed_engine.user_agent

    async def fetch(
        self,
        url: str,
        proxy_policy: str = "default",
        custom_proxy_url: Optional[str] = None,
        etag: Optional[str] = None,
        last_modified: Optional[str] = None,
        max_retries: int = 2,
    ) -> FetchResponse:
        """Fetch feed content with conditional headers, proxy routing, and retry logic."""
        proxy_url = resolve_proxy_for_url(
            target_url=url,
            proxy_policy=proxy_policy,
            custom_proxy_url=custom_proxy_url,
            config=self.config,
        )

        headers = {
            "User-Agent": (
                "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                "Chrome/124.0.0.0 Safari/537.36 PaperFeed/0.1.0"
            ),
            "Accept": "application/rss+xml, application/atom+xml, text/xml, application/xml, */*",
        }
        if etag:
            headers["If-None-Match"] = etag
        if last_modified:
            headers["If-Modified-Since"] = last_modified

        last_error: Optional[str] = None

        for attempt in range(max_retries + 1):
            try:
                # Configure client with proxy if resolved, giving generous connect timeout for proxy tunnels
                async with httpx.AsyncClient(
                    proxy=proxy_url,
                    timeout=httpx.Timeout(self.timeout, connect=20.0),
                    follow_redirects=True,
                ) as client:
                    resp = await client.get(url, headers=headers)

                    if resp.status_code == 304:
                        return FetchResponse(
                            is_modified=False,
                            status_code=304,
                            etag=etag,
                            last_modified=last_modified,
                        )

                    resp.raise_for_status()

                    new_etag = resp.headers.get("ETag") or etag
                    new_last_modified = resp.headers.get("Last-Modified") or last_modified

                    return FetchResponse(
                        is_modified=True,
                        status_code=resp.status_code,
                        content=resp.text,
                        etag=new_etag,
                        last_modified=new_last_modified,
                    )
            except httpx.HTTPStatusError as e:
                last_error = f"{type(e).__name__}: {str(e)}"
                # Deterministic errors like 404 Not Found, 403 Forbidden, 410 Gone won't change on retry
                if e.response.status_code in (401, 403, 404, 410):
                    logger.warning("Fetch failed permanently for %s (Status %d): %s", url, e.response.status_code, last_error)
                    break
                if attempt < max_retries:
                    backoff = 2**attempt
                    logger.warning("Fetch failed for %s (%s). Retrying in %ss...", url, last_error, backoff)
                    await asyncio.sleep(backoff)
                else:
                    logger.error("Fetch exhausted retries for %s: %s", url, last_error)
            except (httpx.TimeoutException, httpx.NetworkError) as e:
                last_error = f"{type(e).__name__}: {str(e)}"
                if attempt < max_retries:
                    backoff = 2**attempt
                    logger.warning("Fetch failed for %s (%s). Retrying in %ss...", url, last_error, backoff)
                    await asyncio.sleep(backoff)
                else:
                    logger.error("Fetch exhausted retries for %s: %s", url, last_error)
            except Exception as e:
                last_error = f"Unexpected error: {str(e)}"
                logger.error("Unexpected fetch failure for %s: %s", url, last_error, exc_info=True)
                break

        return FetchResponse(
            is_modified=False,
            status_code=0,
            content=None,
            error_message=last_error,
        )

