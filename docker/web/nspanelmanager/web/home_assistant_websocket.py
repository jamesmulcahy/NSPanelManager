"""A short-lived connection to Home Assistant's WebSocket API, for the registry commands its REST API doesn't have."""

import json
import ssl

import websocket

from web.home_assistant_api import HomeAssistantError, _is_home_assistant_addon
from web.settings_helper import get_setting_with_default

TIMEOUT_SECONDS = 10


class HomeAssistantCommandError(HomeAssistantError):
    """Home Assistant answered a command with an error, e.g. because the token is not an administrator's."""


class HomeAssistantWebsocket:
    """with HomeAssistantWebsocket() as ha: ha.command("config/label_registry/list"). Every failure is a HomeAssistantError."""

    def __enter__(self):
        address = get_setting_with_default("home_assistant_address")
        token = get_setting_with_default("home_assistant_token")
        if address == "" or token == "":
            raise HomeAssistantError("Home Assistant address and/or access token not configured")

        url = address + ("/core/websocket" if _is_home_assistant_addon() else "/api/websocket")
        url = url.replace("https://", "wss://", 1).replace("http://", "ws://", 1)
        self._next_id = 1
        try:
            # Certificates are not verified, like everywhere else NSPM talks to Home Assistant.
            self._socket = websocket.create_connection(url, timeout=TIMEOUT_SECONDS, sslopt={"cert_reqs": ssl.CERT_NONE, "check_hostname": False})
        except (OSError, ValueError, websocket.WebSocketException) as e:
            raise HomeAssistantError(f"Could not reach Home Assistant: {e}") from e
        try:
            self._receive()  # auth_required
            self._send({"type": "auth", "access_token": token})
            if self._receive().get("type") != "auth_ok":
                raise HomeAssistantError("Home Assistant rejected the access token")
        except BaseException:
            self._socket.close()
            raise
        return self

    def __exit__(self, *exc_info):
        self._socket.close()

    def _send(self, message):
        try:
            self._socket.send(json.dumps(message))
        except (OSError, websocket.WebSocketException) as e:
            raise HomeAssistantError(f"Lost the connection to Home Assistant: {e}") from e

    def _receive(self):
        try:
            message = json.loads(self._socket.recv())
        except (OSError, ValueError, websocket.WebSocketException) as e:
            raise HomeAssistantError(f"Lost the connection to Home Assistant: {e}") from e
        if not isinstance(message, dict):
            raise HomeAssistantError("Home Assistant sent an unexpected message")
        return message

    def command(self, command_type, **fields):
        """Send one command and return its result."""
        message_id = self._next_id
        self._next_id += 1
        self._send({"id": message_id, "type": command_type, **fields})
        while True:
            message = self._receive()
            if message.get("id") != message_id or message.get("type") != "result":
                continue
            if not message.get("success"):
                error = message.get("error") or {}
                raise HomeAssistantCommandError(error.get("message") or error.get("code") or "unknown error")
            return message.get("result")
