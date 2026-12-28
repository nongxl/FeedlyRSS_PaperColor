"""Unit tests for logger sensitive data redaction."""

import logging
from app.core.logger import SensitiveDataFilter


def test_sensitive_data_filter_redacts_tokens_and_passwords():
    """Verify regex filter replaces passwords and tokens with ***REDACTED***."""
    filter_obj = SensitiveDataFilter()

    # Test password redaction
    record1 = logging.LogRecord(
        name="test",
        level=logging.INFO,
        pathname="",
        lineno=0,
        msg="Connecting to proxy with password=super_secret_pwd and host=127.0.0.1",
        args=(),
        exc_info=None,
    )
    filter_obj.filter(record1)
    assert "password=***REDACTED***" in record1.msg
    assert "super_secret_pwd" not in record1.msg

    # Test token redaction
    record2 = logging.LogRecord(
        name="test",
        level=logging.INFO,
        pathname="",
        lineno=0,
        msg="Device handshake token: secret-token-xyz999 received",
        args=(),
        exc_info=None,
    )
    filter_obj.filter(record2)
    assert "token: ***REDACTED***" in record2.msg
    assert "secret-token-xyz999" not in record2.msg

