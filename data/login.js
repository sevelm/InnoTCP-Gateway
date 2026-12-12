"use strict";

const error = new URLSearchParams(location.search).get("error");
const message = document.getElementById("login-error");

if (error === "wait") {
    message.textContent = "Zu viele Anmeldeversuche. Bitte warte 15 Sekunden.";
} else if (error === "credentials") {
    message.textContent = "Benutzername oder Passwort stimmt nicht.";
}
if (error) {
    message.dataset.tone = "error";
    document.getElementById("password").focus();
}
