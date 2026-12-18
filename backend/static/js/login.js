const loginForm = document.getElementById("loginForm");
const loginButton = document.getElementById("loginButton");
const loginError = document.getElementById("loginError");

loginForm.addEventListener("submit", async (event) => {

    event.preventDefault();

    loginError.textContent = "";
    loginButton.disabled = true;
    loginButton.textContent = "Đang đăng nhập...";

    const email =
        document.getElementById("email").value.trim();

    const password =
        document.getElementById("password").value;

    try {

        const response = await fetch(
            "/api/auth/login",
            {
                method: "POST",

                headers: {
                    "Content-Type": "application/json"
                },

                credentials: "same-origin",

                body: JSON.stringify({
                    email: email,
                    password: password
                })
            }
        );

        const data = await response.json();

        if (response.ok && data.authenticated === true) {

            window.location.href = "/dashboard";
            return;
        }

        if (data.reason === "INVALID_CREDENTIALS") {

            loginError.textContent =
                "Email hoặc mật khẩu không chính xác.";

        } else if (data.reason === "ACCOUNT_NOT_ACTIVE") {

            loginError.textContent =
                "Tài khoản hiện không hoạt động.";

        } else if (data.reason === "ADMIN_REQUIRED") {

            loginError.textContent =
                "Tài khoản không có quyền quản trị.";

        } else {

            loginError.textContent =
                "Không thể đăng nhập. Vui lòng thử lại.";
        }

    } catch (error) {

        console.error(error);

        loginError.textContent =
            "Không thể kết nối tới máy chủ.";

    } finally {

        loginButton.disabled = false;
        loginButton.textContent = "Đăng nhập";
    }
});

/* ============================================================
   QUÊN MẬT KHẨU (2 bước: gửi mã email -> nhập mã + mật khẩu mới)
   ============================================================ */

(function () {
    const loginHeading = document.getElementById("loginHeading");
    const forgotForm = document.getElementById("forgotForm");
    const showForgot = document.getElementById("showForgot");
    const backToLogin = document.getElementById("backToLogin");
    const stepTwo = document.getElementById("forgotStepTwo");
    const forgotSubmit = document.getElementById("forgotSubmit");
    const forgotInfo = document.getElementById("forgotInfo");
    const forgotError = document.getElementById("forgotError");
    const forgotHint = document.getElementById("forgotHint");
    const emailInput = document.getElementById("forgotEmail");

    let codeSent = false;

    function setSubmitLabel(text) {
        forgotSubmit.querySelector("span").textContent = text;
    }

    function resetForgot() {
        codeSent = false;
        stepTwo.classList.add("hidden");
        emailInput.readOnly = false;
        forgotInfo.textContent = "";
        forgotError.textContent = "";
        setSubmitLabel("Gửi mã xác nhận");
        forgotForm.reset();
    }

    function openForgot() {
        const typed = document.getElementById("email").value.trim();
        loginForm.classList.add("hidden");
        loginHeading.classList.add("hidden");
        forgotForm.classList.remove("hidden");
        resetForgot();
        emailInput.value = typed;
        emailInput.focus();
    }

    function closeForgot() {
        forgotForm.classList.add("hidden");
        loginForm.classList.remove("hidden");
        loginHeading.classList.remove("hidden");
    }

    async function postJson(url, payload) {
        const response = await fetch(url, {
            method: "POST",
            headers: { "Content-Type": "application/json" },
            credentials: "same-origin",
            body: JSON.stringify(payload)
        });
        let data = {};
        try {
            data = await response.json();
        } catch (e) {
            data = {};
        }
        return { ok: response.ok, data: data };
    }

    showForgot.addEventListener("click", openForgot);
    backToLogin.addEventListener("click", closeForgot);

    forgotForm.addEventListener("submit", async (event) => {
        event.preventDefault();
        forgotError.textContent = "";
        forgotInfo.textContent = "";
        forgotSubmit.disabled = true;

        try {
            if (!codeSent) {
                const result = await postJson("/api/auth/forgot", {
                    email: emailInput.value.trim()
                });
                if (result.ok && result.data.status === "ok") {
                    codeSent = true;
                    emailInput.readOnly = true;
                    stepTwo.classList.remove("hidden");
                    forgotHint.textContent =
                        "Nhập mã 6 số trong email và đặt mật khẩu mới.";
                    forgotInfo.textContent = result.data.message || "Đã gửi mã xác nhận.";
                    setSubmitLabel("Đặt lại mật khẩu");
                    document.getElementById("forgotCode").focus();
                } else {
                    forgotError.textContent =
                        result.data.message || "Không thể gửi mã xác nhận.";
                }
                return;
            }

            const result = await postJson("/api/auth/reset", {
                email: emailInput.value.trim(),
                code: document.getElementById("forgotCode").value.trim(),
                new_password: document.getElementById("forgotNewPassword").value,
                confirm_password: document.getElementById("forgotConfirmPassword").value
            });

            if (result.ok && result.data.status === "ok") {
                closeForgot();
                loginError.style.color = "#15803d";
                loginError.textContent =
                    "Đặt lại mật khẩu thành công. Hãy đăng nhập bằng mật khẩu mới.";
                setTimeout(() => {
                    loginError.style.color = "";
                }, 8000);
            } else {
                forgotError.textContent =
                    result.data.message || "Không thể đặt lại mật khẩu.";
            }
        } catch (error) {
            console.error(error);
            forgotError.textContent = "Không thể kết nối tới máy chủ.";
        } finally {
            forgotSubmit.disabled = false;
        }
    });
})();
