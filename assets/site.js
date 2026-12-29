(function () {
  var STORAGE_KEY = 'tjcap_lang';

  function applyLang(lang) {
    var allowed = { 'zh-Hant': true, en: true, ja: true };
    if (!allowed[lang]) lang = 'en';
    document.documentElement.setAttribute('data-lang', lang);
    document.documentElement.setAttribute('lang', lang);
    var btns = document.querySelectorAll('[data-set-lang]');
    btns.forEach(function (btn) {
      btn.classList.toggle('active', btn.getAttribute('data-set-lang') === lang);
      btn.setAttribute('aria-pressed', btn.getAttribute('data-set-lang') === lang ? 'true' : 'false');
    });
    try { localStorage.setItem(STORAGE_KEY, lang); } catch (e) {}
  }

  function detectLang() {
    var params = new URLSearchParams(window.location.search);
    var q = params.get('lang');
    if (q === 'zh' || q === 'zh-TW' || q === 'zh-Hant') return 'zh-Hant';
    if (q === 'ja' || q === 'jp') return 'ja';
    if (q === 'en') return 'en';
    try {
      var saved = localStorage.getItem(STORAGE_KEY);
      if (saved === 'zh-Hant' || saved === 'en' || saved === 'ja') return saved;
    } catch (e) {}
    var nav = (navigator.language || 'zh-Hant').toLowerCase();
    if (nav.indexOf('ja') === 0) return 'ja';
    if (nav.indexOf('zh') === 0) return 'zh-Hant';
    return 'en';
  }

  // Only auto-switch on the trilingual hub page (which declares data-hub="true")
  if (document.documentElement.getAttribute('data-hub') === 'true') {
    applyLang(detectLang());
    document.querySelectorAll('[data-set-lang]').forEach(function (btn) {
      btn.addEventListener('click', function () {
        applyLang(btn.getAttribute('data-set-lang'));
      });
    });
  }

  // Copy buttons
  document.querySelectorAll('[data-copy-text]').forEach(function (btn) {
    btn.addEventListener('click', function () {
      var text = btn.getAttribute('data-copy-text');
      if (text === '__PAGE_URL__') text = window.location.href;
      var orig = btn.textContent;
      var doneLabel = btn.getAttribute('data-copied-label') || 'Copied!';
      if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(text).then(function () {
          btn.textContent = doneLabel;
          setTimeout(function () { btn.textContent = orig; }, 1800);
        }).catch(function () {
          window.prompt('Copy:', text);
        });
      } else {
        window.prompt('Copy:', text);
      }
    });
  });
})();
