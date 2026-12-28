"""Unit tests for configuration loading, overrides, and security checks."""

import os
from pathlib import Path
import pytest
from app.core.config import AppConfig, load_config


def test_default_config_values():
    """Verify default values when no configuration file is loaded."""
    config = AppConfig()
    assert config.server.port == 8000
    assert config.server.host == "0.0.0.0"
    assert config.server.environment == "development"
    assert config.reading_queue.target_inventory_minutes == 120
    assert config.reading_queue.low_inventory_threshold_minutes == 45
    assert config.media_engine.target_display.width == 400
    assert config.media_engine.target_display.height == 600
    assert config.media_engine.target_display.color_palette == "spectra_6"


def test_sanitized_dict_redacts_sensitive_keys():
    """Ensure sensitive tokens, passwords, and secret keys are hidden."""
    config = AppConfig()
    config.server.secret_key = "my-top-secret"
    config.device.device_token = "my-device-token-12345"
    config.proxy.default.password = "my-proxy-password"

    sanitized = config.get_sanitized_dict()
    assert sanitized["server"]["secret_key"] == "***REDACTED***"
    assert sanitized["device"]["device_token"] == "***REDACTED***"
    assert sanitized["proxy"]["default"]["password"] == "***REDACTED***"


def test_production_environment_rejects_insecure_defaults(monkeypatch):
    """Production mode must throw ValueError if secret key is empty or default."""
    monkeypatch.setenv("PAPERFEED_ENV", "production")
    monkeypatch.setenv("PAPERFEED_SECRET_KEY", "default-insecure-dev-key")

    with pytest.raises(ValueError, match="Security Alert"):
        load_config()


def test_environment_variable_overrides(monkeypatch):
    """Verify environment variables take precedence over defaults."""
    monkeypatch.setenv("PAPERFEED_PORT", "9999")
    monkeypatch.setenv("PAPERFEED_HOST", "127.0.0.1")
    monkeypatch.setenv("PAPERFEED_ENV", "test")

    config = load_config()
    assert config.server.port == 9999
    assert config.server.host == "127.0.0.1"
    assert config.server.environment == "test"

