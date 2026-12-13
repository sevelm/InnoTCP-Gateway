"use strict";

const error = new URLSearchParams(location.search).get("error");
const message = document.getElementById("login-error");

if (error === "wait") {
    message.textContent = "Too many login attempts. Please wait 15 seconds.";
} else if (error === "credentials") {
    message.textContent = "Incorrect username or password.";
}
if (error) {
    message.dataset.tone = "error";
    document.getElementById("password").focus();
}
