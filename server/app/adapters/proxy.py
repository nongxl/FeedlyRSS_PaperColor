"""Outbound Proxy Resolution and Routing."""

from __future__ import annotations

from typing import Optional
from urllib.parse import urlparse
from app.core.config import AppConfig


def resolve_proxy_for_url(
    target_url: str,
    proxy_policy: str = "default",
    custom_proxy_url: Optional[str] = None,
    config: Optional[AppConfig] = None,
) -> Optional[str]:
    """Resolve outbound proxy URL for a target feed or external resource."""
    # 1. Explicit feed-level override: Direct connection
    if proxy_policy == "direct":
        return None

    # 2. Explicit feed-level override: Custom proxy URL
    if proxy_policy == "custom" and custom_proxy_url:
        return custom_proxy_url

    if not config:
        return None

    parsed_target = urlparse(target_url)
    hostname = (parsed_target.hostname or "").lower()

    # 3. Check domain-specific overrides in configuration
    for rule in config.proxy.overrides:
        if rule.domain.lower() in hostname:
            if rule.type == "direct":
                return None
            auth = f"{rule.username}:{rule.password}@" if rule.username else ""
            return f"{rule.type}://{auth}{rule.host}:{rule.port}"

    # 4. Check global default proxy
    default = config.proxy.default
    if default.enabled:
        if default.type == "direct":
            return None
        auth = f"{default.username}:{default.password}@" if default.username else ""
        return f"{default.type}://{auth}{default.host}:{default.port}"

    return None

