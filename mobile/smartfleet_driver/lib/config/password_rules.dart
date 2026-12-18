/// Client-side check mirroring the server rule: >= 8 chars with letters and digits.
String? validateNewPassword(String password, String confirm) {
  if (password.length < 8) {
    return 'Mật khẩu mới phải có ít nhất 8 ký tự.';
  }
  if (!RegExp(r'[A-Za-z]').hasMatch(password) ||
      !RegExp(r'\d').hasMatch(password)) {
    return 'Mật khẩu mới phải gồm cả chữ và số.';
  }
  if (password != confirm) {
    return 'Hai lần nhập mật khẩu không khớp.';
  }
  return null;
}
