/**
 * Security-hardened QR payload parser & classifier (fixes H-1, H-9).
 * - Strips & flags ALL Unicode format/bidi/invisible/variation/tag spoof chars (\p{Cf}, tags, C0/C1).
 * - Normalizes whitespace/control chars before scheme & USSD detection (prevents \t/\r/\n bypasses).
 * - Strictly allowlists ONLY http: and https: URLs as clickable links; warns on http:, local IPs, Punycode,
 *   and refuses clickable links on URLs carrying embedded credentials (user:pass@).
 * - Blocks USSD/MMI dialer codes (*, #, fullwidth, multi-encoded) and short/emergency numbers (< 7 digits).
 * - Preserves '@' in mailto: links; marks Wi-Fi passwords (even without SSID), OTP secrets, and URL passwords sensitive.
 */

const INVISIBLE_OR_CONTROL_RE =
  /[\u0000-\u0008\u000B\u000C\u000E-\u001F\u007F-\u009F\u00AD\u034F\u061C\u115F\u1160\u17B4\u17B5\u180E\u200B-\u200F\u2028-\u202E\u2060-\u206F\u3164\uFE00-\uFE0F\uFEFF\uFFA0\u{E0000}-\u{E007F}\u{E0100}-\u{E01EF}\p{Cf}]/gu;

const DANGEROUS_SCHEME_RE =
  /^(javascript|vbscript|data|file|blob|filesystem|intent|chrome|about|ms-msdt|wtai|itms-services|search-ms|ms-officecmd|mhtml|smb|sms|smsto):/i;

export function sanitizeDisplayText(raw) {
  const str = typeof raw === "string" ? raw : "";
  INVISIBLE_OR_CONTROL_RE.lastIndex = 0;
  const hadHiddenControl = INVISIBLE_OR_CONTROL_RE.test(str);
  INVISIBLE_OR_CONTROL_RE.lastIndex = 0;
  const safeText = hadHiddenControl ? str.replace(INVISIBLE_OR_CONTROL_RE, "") : str;
  return { safeText, hadHiddenControl };
}

function stripSingleLine(val) {
  return val.replace(/[\r\n\t]+/g, " ").trim();
}

function unescapeWifiField(val) {
  let out = "";
  for (let i = 0; i < val.length; i += 1) {
    if (val[i] === "\\" && i + 1 < val.length) {
      i += 1;
      out += val[i];
    } else {
      out += val[i];
    }
  }
  return out;
}

function parseWifi(raw) {
  if (!/^WIFI:/i.test(raw)) return null;
  const body = raw.slice(5);
  const fields = { type: "", ssid: "", password: "", hidden: false, hasPassField: false };
  let i = 0;
  while (i < body.length) {
    if (body[i] === ";") {
      i += 1;
      continue;
    }
    const colon = body.indexOf(":", i);
    if (colon < 0) break;
    const key = body.slice(i, colon).trim().toUpperCase();
    let j = colon + 1;
    let val = "";
    while (j < body.length) {
      if (body[j] === "\\" && j + 1 < body.length) {
        val += body[j] + body[j + 1];
        j += 2;
      } else if (body[j] === ";") {
        j += 1;
        break;
      } else {
        val += body[j];
        j += 1;
      }
    }
    const clean = stripSingleLine(sanitizeDisplayText(unescapeWifiField(val)).safeText);
    if (key === "T") fields.type = clean;
    else if (key === "S") fields.ssid = clean;
    else if (key === "P") {
      fields.password = clean;
      fields.hasPassField = clean.length > 0;
    } else if (key === "H") {
      fields.hidden = clean.toLowerCase() === "true";
    }
    i = j;
  }
  if (!fields.ssid && !fields.hasPassField) return null;
  return fields;
}

function parseOtp(uriStr) {
  try {
    const u = new URL(uriStr);
    const kind = u.hostname || "totp";
    const label = decodeURIComponent((u.pathname || "").replace(/^\/+/, ""));
    const issuer = u.searchParams.get("issuer") || "";
    const secret = u.searchParams.get("secret") || u.searchParams.get("data") || "";
    return {
      otpType: stripSingleLine(sanitizeDisplayText(kind).safeText),
      label: stripSingleLine(sanitizeDisplayText(label).safeText),
      issuer: stripSingleLine(sanitizeDisplayText(issuer).safeText),
      secret: sanitizeDisplayText(secret).safeText,
    };
  } catch {
    return { otpType: "otp", label: "", issuer: "", secret: "" };
  }
}

function iterativeDecode(s) {
  let cur = s;
  for (let i = 0; i < 3; i += 1) {
    try {
      const next = decodeURIComponent(cur);
      if (next === cur) break;
      cur = next;
    } catch {
      break;
    }
  }
  return cur;
}

function isLocalOrPrivateHost(hostname) {
  const h = hostname.toLowerCase().replace(/^\[|\]$/g, "");
  if (h === "localhost" || h.endsWith(".localhost") || h.endsWith(".local") || h === "::1" || h === "0.0.0.0") {
    return true;
  }
  const m = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.exec(h);
  if (!m) return false;
  const a = Number(m[1]);
  const b = Number(m[2]);
  return (
    a === 127 ||
    a === 10 ||
    (a === 192 && b === 168) ||
    (a === 169 && b === 254) ||
    (a === 172 && b >= 16 && b <= 31) ||
    a === 0
  );
}

export function analyzePayload(rawText) {
  const raw = typeof rawText === "string" ? rawText : "";
  const { safeText, hadHiddenControl } = sanitizeDisplayText(raw);
  const trimmed = safeText.trim();
  // Normalized form with tabs/CR/LF removed so scheme/USSD checks match WHATWG parser behavior
  const schemeNorm = trimmed.replace(/[\t\r\n]+/g, "");
  const warnings = [];

  if (hadHiddenControl) {
    warnings.push("warn_bidi");
  }

  // 1. Sensitive 2FA / TOTP URI (always masked & RAM-only)
  if (/^otpauth(-migration)?:\/\//i.test(schemeNorm)) {
    const otp = parseOtp(schemeNorm);
    return {
      kind: "otp",
      raw,
      displayText: safeText,
      safeUrl: null,
      origin: null,
      wifi: null,
      otp,
      sensitive: true,
      warnings,
    };
  }

  // 2. Wi-Fi QR configuration (also catches password-only WIFI: with missing S:)
  const wifi = parseWifi(schemeNorm);
  if (wifi) {
    return {
      kind: "wifi",
      raw,
      displayText: safeText,
      safeUrl: null,
      origin: null,
      wifi,
      otp: null,
      sensitive: Boolean(wifi.password),
      warnings,
    };
  }

  // 3. Explicitly detect & refuse dangerous executable/OS schemes
  if (DANGEROUS_SCHEME_RE.test(schemeNorm)) {
    warnings.push("warn_dangerous_scheme");
    return {
      kind: "danger",
      raw,
      displayText: safeText,
      safeUrl: null,
      origin: null,
      wifi: null,
      otp: null,
      sensitive: false,
      warnings,
    };
  }

  // 4. Telephone URI: block USSD/MMI (*, #, fullwidth, multi-encoded) & short/emergency numbers (<7 digits)
  if (/^tel:/i.test(schemeNorm)) {
    const numberPart = schemeNorm.slice(4).trim();
    const decodedNum = iterativeDecode(numberPart);
    if (/[*#＊＃]/.test(numberPart) || /[*#＊＃]/.test(decodedNum)) {
      warnings.push("warn_ussd");
      return {
        kind: "danger",
        raw,
        displayText: safeText,
        safeUrl: null,
        origin: null,
        wifi: null,
        otp: null,
        sensitive: false,
        warnings,
      };
    }
    const digitsOnly = numberPart.replace(/[^\d]/g, "");
    if (/^\+?[0-9][0-9\s\-().]{5,24}$/.test(numberPart) && digitsOnly.length >= 7) {
      return {
        kind: "tel",
        raw,
        displayText: numberPart,
        safeUrl: `tel:${numberPart.replace(/[\s\-()]/g, "")}`,
        origin: numberPart,
        wifi: null,
        otp: null,
        sensitive: false,
        warnings,
      };
    }
    return {
      kind: "text",
      raw,
      displayText: safeText,
      safeUrl: null,
      origin: null,
      wifi: null,
      otp: null,
      sensitive: false,
      warnings,
    };
  }

  // 5. Email URI (strictly validated; preserves '@' without %40 encoding!)
  if (/^mailto:/i.test(schemeNorm)) {
    const addr = schemeNorm.slice(7).split("?")[0].trim();
    const at = addr.indexOf("@");
    if (at > 0 && at === addr.lastIndexOf("@")) {
      const local = addr.slice(0, at);
      const domain = addr.slice(at + 1);
      if (
        /^[A-Za-z0-9.!#$%&'*+/=?^_`{|}~-]{1,64}$/.test(local) &&
        /^[A-Za-z0-9.-]+\.[A-Za-z]{2,63}$/.test(domain) &&
        !domain.startsWith(".") &&
        !domain.endsWith(".") &&
        !domain.includes("..")
      ) {
        return {
          kind: "email",
          raw,
          displayText: addr,
          safeUrl: `mailto:${encodeURIComponent(local)}@${domain}`,
          origin: addr,
          wifi: null,
          otp: null,
          sensitive: false,
          warnings,
        };
      }
    }
  }

  // 6. Strict http:// or https:// URL allowlist
  if (/^https?:\/\//i.test(schemeNorm)) {
    try {
      const u = new URL(schemeNorm);
      if (u.protocol === "http:" || u.protocol === "https:") {
        const hasCreds = Boolean(u.username || u.password);
        if (hasCreds) warnings.push("warn_userinfo_url");
        if (u.protocol === "http:") warnings.push("warn_http_insecure");
        if (u.hostname.includes("xn--")) warnings.push("warn_punycode");
        if (isLocalOrPrivateHost(u.hostname)) warnings.push("warn_local_network");
        return {
          kind: "url",
          raw,
          displayText: u.href,
          // Never provide a 1-tap clickable link when credentials are embedded in URL!
          safeUrl: hasCreds ? null : u.href,
          origin: u.origin,
          wifi: null,
          otp: null,
          sensitive: Boolean(u.password),
          warnings,
        };
      }
    } catch {
      // Malformed URL falls through to plain text
    }
  }

  // 7. Plain text fallback
  return {
    kind: "text",
    raw,
    displayText: safeText,
    safeUrl: null,
    origin: null,
    wifi: null,
    otp: null,
    sensitive: false,
    warnings,
  };
}
