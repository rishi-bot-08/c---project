// Real browser speech recognition for the mic buttons, with a safe fallback
// for browsers that don't support the Web Speech API.
const voiceSamples = [
  "என்னிடம் 3 கிலோ பேப்பர் இருக்கு, pickup வேண்டும்.",
  "मेरे पास 2 किलो प्लास्टिक की बोतलें हैं, pickup चाहिए।",
  "I have an old mixer grinder and some cables for e-waste pickup.",
];

function getLangCode() {
  const v = document.getElementById('langSelect').value;
  return v === 'ta' ? 'ta-IN' : v === 'hi' ? 'hi-IN' : 'en-IN';
}

let activeRecognition = null;

/**
 * Starts (or stops, on a second click) voice capture on the given button.
 * handlers.onUpdate(text)  — called repeatedly with the live/interim transcript.
 * handlers.onFinal(text)   — called once with the final transcript, or a
 *                            sample phrase if live recognition isn't available.
 */
function startVoiceCapture(btn, defaultLabel, fallbackSamples, handlers) {
  if (activeRecognition) {
    activeRecognition.stop();
    activeRecognition = null;
    return;
  }
  const SR = window.SpeechRecognition || window.webkitSpeechRecognition;

  const runFallback = () => {
    btn.classList.add('listening');
    btn.textContent = t('common_listening');
    setTimeout(() => {
      btn.classList.remove('listening');
      btn.textContent = defaultLabel;
      toast(t('common_mic_unavailable'));
      handlers.onFinal(fallbackSamples[Math.floor(Math.random() * fallbackSamples.length)]);
    }, 1000);
  };

  if (!SR) { runFallback(); return; }

  let handled = false;
  let finalTranscript = '';
  const recog = new SR();
  recog.lang = getLangCode();
  recog.interimResults = true;
  recog.maxAlternatives = 1;

  recog.onstart = () => {
    btn.classList.add('listening');
    btn.textContent = t('common_listening_stop');
  };
  recog.onresult = (e) => {
    let interim = '';
    for (let i = e.resultIndex; i < e.results.length; i++) {
      const tr = e.results[i][0].transcript;
      if (e.results[i].isFinal) finalTranscript += tr + ' ';
      else interim += tr;
    }
    if (handlers.onUpdate) handlers.onUpdate((finalTranscript + interim).trim());
  };
  recog.onerror = () => {
    if (handled) return;
    handled = true;
    activeRecognition = null;
    btn.classList.remove('listening');
    btn.textContent = defaultLabel;
    toast(t('common_mic_error'));
    handlers.onFinal(fallbackSamples[Math.floor(Math.random() * fallbackSamples.length)]);
  };
  recog.onend = () => {
    btn.classList.remove('listening');
    btn.textContent = defaultLabel;
    activeRecognition = null;
    if (handled) return;
    handled = true;
    if (handlers.onFinal) handlers.onFinal(finalTranscript.trim());
  };

  try {
    activeRecognition = recog;
    recog.start();
  } catch (err) {
    activeRecognition = null;
    runFallback();
  }
}