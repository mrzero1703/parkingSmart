const statusText = document.getElementById('status');
const parkingStatus = document.getElementById('parking-status');
const barrierState = document.getElementById('barrier-state');
const total = document.getElementById('total');
const occupied = document.getElementById('occupied');
const free = document.getElementById('free');
const gateButton = document.getElementById('gate-open-button');
const gateFeedback = document.getElementById('gate-feedback');
const historySummary = document.getElementById('history-summary');
const historyWarning = document.getElementById('history-warning');
const historyRows = document.getElementById('history-rows');
const historyForm = document.getElementById('history-form');
const historyDate = document.getElementById('history-date');
const historyUid = document.getElementById('history-uid');
const historySource = document.getElementById('history-source');
const historyPages = document.getElementById('history-pages');
const historyPrev = document.getElementById('history-prev');
const historyNext = document.getElementById('history-next');
const arrivalCount = document.getElementById('arrivals');
const departureCount = document.getElementById('departures');
const trafficCanvas = document.getElementById('traffic-chart');
const trafficMessage = document.getElementById('traffic-message');
const trafficRange = document.getElementById('traffic-range');
const trafficMinimum = document.getElementById('traffic-min');
const trafficMaximum = document.getElementById('traffic-max');
const trafficAverage = document.getElementById('traffic-average');
const trafficContext = trafficCanvas.getContext('2d');
const dashboard = document.getElementById('dashboard');
const settings = document.getElementById('settings');
const dashboardLink = document.getElementById('dashboard-link');
const settingsLink = document.getElementById('settings-link');
const wifiForm = document.getElementById('wifi-form');
const wifiFields = document.getElementById('wifi-fields');
const wifiSsid = document.getElementById('wifi-ssid');
const wifiPassword = document.getElementById('wifi-password');
const wifiHint = document.getElementById('wifi-hint');
const wifiFeedback = document.getElementById('wifi-feedback');
const wifiStatus = document.getElementById('wifi-status');
const wifiNetwork = document.getElementById('wifi-network');
const wifiAddress = document.getElementById('wifi-address');
const slotList = document.getElementById('slot-list');

const topics = {
  status: 'parking/device/status',
  heartbeat: 'parking/device/heartbeat',
  slots: 'parking/slots',
  barrier: 'parking/barrier',
  event: 'parking/event',
  gateAck: 'parking/cmd/barrier/ack'
};
const gateCommandTopic = 'parking/cmd/barrier';
const wifiCommandTopic = 'parking/cmd/wifi';
const historyQueryTopic = 'parking/history/query';
const historyResultTopic = 'parking/history/result';
const useHistoryDatabase = window.parkingMqttConfig?.historyDatabase === true;
const mqttStorageKey = 'parking.mqtt.v1';
const heartbeatTimeoutMs = 30_000;
const reconnectPeriodMs = 5_000;
const wifiRequestTimeoutMs = 90_000;
const hourlyFee = 5000;
const historyLimit = 1000;
const historyPageSize = 25;
const hoursPerDay = 24;
const secondsPerHour = 3600;
const secondsPerDay = hoursPerDay * secondsPerHour;
const vietnamOffsetSeconds = 7 * secondsPerHour;
const dateFormat = new Intl.DateTimeFormat('vi-VN', {
  timeZone: 'Asia/Ho_Chi_Minh', dateStyle: 'full'
});
const timeFormat = new Intl.DateTimeFormat('vi-VN', {
  timeZone: 'Asia/Ho_Chi_Minh', hourCycle: 'h23',
  day: '2-digit', month: '2-digit', year: 'numeric',
  hour: '2-digit', minute: '2-digit', second: '2-digit'
});
const moneyFormat = new Intl.NumberFormat('vi-VN', { style: 'currency', currency: 'VND' });
const tickets = new Map();

let traffic = null;
let plottedHour = -1;
let trafficRangeHours = 24;
let historyKey = '';
let historyToday = '';
let historyFilter = { day: '', uid: '', offset: 0 };
let databaseHistory = null;
let historySubscribed = false;
let historyRequestId = '';
let historyRequestTimer = null;
let historyRefreshTimer = null;
let historyNotice = '';
let mqttClient = null;
let mqttReady = false;
let mqttSecure = false;
let mqttStatus = 'Đang kết nối MQTT…';
let online = false;
let lastHeartbeat = null;
let espReportedOffline = false;
let slots = null;
let barrier = null;
let gateRequestId = 0;
let gateTimeout = null;
let wifiRequestId = 0;
let wifiTimeout = null;

function showView() {
  const settingsOpen = window.location.hash === '#settings';
  dashboard.hidden = settingsOpen;
  settings.hidden = !settingsOpen;
  const activeLink = settingsOpen ? settingsLink : dashboardLink;
  const inactiveLink = settingsOpen ? dashboardLink : settingsLink;
  activeLink.setAttribute('aria-current', 'page');
  inactiveLink.removeAttribute('aria-current');
  if (!settingsOpen) drawTraffic();
}

function renderParking() {
  const liveSlots = online ? slots : null;
  const cars = liveSlots?.filter(Boolean).length;
  total.textContent = liveSlots?.length ?? '–';
  occupied.textContent = cars ?? '–';
  free.textContent = liveSlots ? liveSlots.length - cars : '–';

  if (!liveSlots) {
    slotList.textContent = 'Chưa nhận dữ liệu cảm biến.';
    return;
  }
  const fragment = document.createDocumentFragment();
  for (const [index, hasCar] of liveSlots.entries()) {
    const card = document.createElement('div');
    card.className = 'slot-card';
    card.dataset.occupied = String(Boolean(hasCar));
    const title = document.createElement('strong');
    title.textContent = `Ô ${index + 1}`;
    const state = document.createElement('span');
    state.textContent = hasCar ? 'Có xe' : 'Trống';
    card.append(title, state);
    fragment.append(card);
  }
  slotList.replaceChildren(fragment);
}

function renderBarrier() {
  const state = online && barrier ? barrier : 'UNKNOWN';
  if (barrierState.dataset.state === state) return;
  barrierState.dataset.state = state;
  if (state === 'OPEN') barrierState.textContent = 'Đang mở';
  else if (state === 'CLOSE') barrierState.textContent = 'Đã đóng';
  else barrierState.textContent = 'Chưa có dữ liệu';
}

function updateGateButton() {
  gateButton.disabled = !online || gateRequestId !== 0 || wifiRequestId !== 0;
}

function finishGateRequest(message) {
  clearTimeout(gateTimeout);
  gateRequestId = 0;
  gateFeedback.textContent = message;
  updateGateButton();
}

function renderConnection() {
  const wasOnline = online;
  const mqttConnected = Boolean(mqttReady && mqttClient?.connected);
  online = mqttConnected && Boolean(lastHeartbeat && performance.now() - lastHeartbeat.receivedAt < heartbeatTimeoutMs);
  const connectionLabel = online ? 'Online' : 'Offline';
  if (statusText.textContent !== connectionLabel) {
    statusText.textContent = connectionLabel;
    statusText.dataset.state = online ? 'online' : 'offline';
  }

  let message = mqttStatus;
  if (mqttConnected) {
    if (online) {
      message = slots ? (slots.every(Boolean) ? 'Bãi đã đầy' : 'Bãi còn chỗ') : 'ESP32 đã kết nối. Đang chờ cảm biến.';
    } else {
      message = espReportedOffline || lastHeartbeat
        ? 'ESP32 đã mất kết nối.' : 'MQTT đã kết nối. Đang chờ tín hiệu ESP32…';
    }
  }
  if (parkingStatus.textContent !== message) parkingStatus.textContent = message;
  const wifiMessage = online ? 'ESP32 đã kết nối Wi-Fi' : 'Chưa xác nhận kết nối Wi-Fi';
  if (wifiStatus.textContent !== wifiMessage) wifiStatus.textContent = wifiMessage;
  wifiNetwork.textContent = online && lastHeartbeat.ssid ? lastHeartbeat.ssid : '–';
  wifiAddress.textContent = online ? lastHeartbeat.ip : '–';
  wifiFields.disabled = !online || !mqttSecure || !lastHeartbeat?.wifiNonce || wifiRequestId !== 0;
  let hint = 'Chọn mạng 2,4 GHz có Internet. Để trống mật khẩu nếu mạng mở.';
  if (!online) hint = 'Cần kết nối ESP32 với MQTT trước khi đổi Wi-Fi từ trang web.';
  else if (!mqttSecure) hint = 'Kết nối MQTT qua WSS để gửi mật khẩu Wi-Fi.';
  else if (!lastHeartbeat.wifiNonce) hint = 'Nạp phiên bản firmware ESP32 hỗ trợ đổi Wi-Fi từ trang web.';
  if (wifiHint.textContent !== hint) wifiHint.textContent = hint;

  if (wasOnline !== online) renderParking();
  renderBarrier();
  if (!online && gateRequestId) finishGateRequest('Mất kết nối khi đang chờ Uno xác nhận.');
  updateGateButton();
}

function setMqttStatus(message) {
  mqttStatus = message;
  renderConnection();
}

function resetMqttState() {
  mqttReady = false;
  lastHeartbeat = null;
  espReportedOffline = false;
  slots = null;
  barrier = null;
  historySubscribed = false;
  if (databaseHistory || historyRequestId) {
    cancelHistoryRequest();
    databaseHistory = null;
    displayHistory();
  }
}

function disconnectMqtt(message) {
  const client = mqttClient;
  mqttClient = null;
  mqttSecure = false;
  client?.end(true);
  resetMqttState();
  setMqttStatus(message);
}

function connectMqtt({ url, username, password }) {
  setMqttStatus('Đang kết nối MQTT…');
  loadHistory(url, username);
  if (!window.mqtt?.connect) {
    setMqttStatus('Thiếu thư viện MQTT.js trong thư mục vendor.');
    return;
  }
  let client;
  try {
    client = window.mqtt.connect(url, {
      clientId: 'parking_web_' + Math.random().toString(16).slice(2, 12),
      username,
      password,
      protocolVersion: 4,
      clean: true,
      keepalive: 15,
      connectTimeout: 10_000,
      reconnectPeriod: reconnectPeriodMs,
      reconnectOnConnackError: true,
      resubscribe: false,
      queueQoSZero: false
    });
  } catch {
    setMqttStatus('Không mở được kết nối WebSocket. Kiểm tra địa chỉ MQTT.');
    return;
  }
  mqttClient = client;
  mqttSecure = url.startsWith('wss:');
  renderConnection();

  client.on('connect', () => {
    if (client !== mqttClient) return;
    resetMqttState();
    setMqttStatus('Đã kết nối broker. Đang đăng ký dữ liệu…');
    const subscriptions = Object.values(topics);
    client.subscribe(subscriptions, { qos: 1 }, (error, granted) => {
      if (client !== mqttClient || !client.connected) return;
      mqttReady = !error && granted?.length === subscriptions.length && granted.every(({ qos }) => qos <= 2);
      setMqttStatus(mqttReady
        ? 'Đã kết nối broker MQTT.'
        : 'Broker từ chối đăng ký dữ liệu. Kiểm tra quyền subscribe của tài khoản web.');
      if (mqttReady && useHistoryDatabase) {
        client.subscribe(historyResultTopic, { qos: 1 }, (historyError, historyGranted) => {
          if (client !== mqttClient || !client.connected) return;
          historySubscribed = !historyError && historyGranted?.[0]?.qos <= 2;
          if (historySubscribed) requestHistory();
          else {
            historyNotice = 'Tài khoản chưa có quyền đọc lịch sử SQLite.';
            displayHistory();
          }
        });
      }
    });
  });
  client.on('message', (topic, payload, packet) => {
    if (client === mqttClient && client.connected) handleMqttMessage(topic, payload, packet);
  });
  client.on('close', () => {
    if (client !== mqttClient) return;
    resetMqttState();
    setMqttStatus('Mất kết nối MQTT. Đang chờ kết nối lại…');
  });
  client.on('reconnect', () => {
    if (client === mqttClient) setMqttStatus('Đang kết nối lại MQTT…');
  });
  client.on('error', error => {
    if (client !== mqttClient) return;
    if ([2, 4, 5].includes(error.code)) {
      disconnectMqtt('Broker từ chối kết nối. Kiểm tra cấu hình MQTT của trang.');
    } else if (!client.connected) {
      setMqttStatus('Không kết nối được broker MQTT. Kiểm tra mạng và địa chỉ WebSocket.');
    }
  });
}

function parseMqttUrl(value) {
  const url = new URL(value);
  if (!['wss:', 'ws:'].includes(url.protocol) || url.username || url.password || url.hash ||
      (window.location.protocol === 'https:' && url.protocol === 'ws:')) throw new Error('Invalid MQTT URL');
  if (url.pathname === '/') url.pathname = '/mqtt';
  return url.href;
}

function startMqtt() {
  let config = window.parkingMqttConfig;
  if (!config?.username && !config?.password) {
    try {
      config = JSON.parse(localStorage.getItem(mqttStorageKey));
    } catch { /* The browser may block storage when opened as a local file. */ }
  }
  if (typeof config?.username !== 'string' || !config.username.trim() ||
      typeof config.password !== 'string' || !config.password) {
    setMqttStatus('Trang chưa có cấu hình MQTT.');
    return;
  }

  let url;
  try {
    url = parseMqttUrl(config.url);
  } catch {
    setMqttStatus('Địa chỉ MQTT của trang không hợp lệ.');
    return;
  }
  connectMqtt({ url, username: config.username.trim(), password: config.password });
}

function decodeSsid(hex) {
  if (typeof hex !== 'string' || !/^(?:[\dA-Fa-f]{2}){1,32}$/.test(hex)) return '';
  return new TextDecoder().decode(Uint8Array.from(hex.match(/.{2}/g), part => parseInt(part, 16)));
}

function finishWifiRequest(message) {
  clearTimeout(wifiTimeout);
  wifiRequestId = 0;
  wifiFeedback.textContent = message;
  renderConnection();
}

wifiForm.addEventListener('submit', event => {
  event.preventDefault();
  renderConnection();
  if (wifiFields.disabled) return;

  const encoder = new TextEncoder();
  const ssid = encoder.encode(wifiSsid.value);
  const password = wifiPassword.value;
  if (ssid.length < 1 || ssid.length > 32 || ssid.includes(0)) {
    wifiFeedback.textContent = 'Tên Wi-Fi phải dài từ 1 đến 32 byte.';
    return;
  }
  if (password && !/^(?:[ -~]{8,63}|[\da-fA-F]{64})$/.test(password)) {
    wifiFeedback.textContent = 'Mật khẩu cần 8–63 ký tự ASCII hoặc 64 ký tự hex.';
    return;
  }

  const id = crypto.getRandomValues(new Uint32Array(1))[0] || 1;
  const key = encoder.encode(password);
  // Frame: session nonce (LE32), request ID (LE32), SSID length, SSID, password.
  const payload = new Uint8Array(9 + ssid.length + key.length);
  const header = new DataView(payload.buffer);
  header.setUint32(0, lastHeartbeat.wifiNonce, true);
  header.setUint32(4, id, true);
  payload[8] = ssid.length;
  payload.set(ssid, 9);
  payload.set(key, 9 + ssid.length);
  wifiPassword.value = '';
  wifiRequestId = id;
  wifiFeedback.textContent = 'Đã gửi yêu cầu. Đang chờ ESP32 thử Wi-Fi mới…';
  wifiTimeout = setTimeout(() => finishWifiRequest('Chưa nhận được kết quả. Kiểm tra quyền MQTT và kết nối ESP32.'), wifiRequestTimeoutMs);
  renderConnection();
  mqttClient.publish(wifiCommandTopic, payload, { qos: 0, retain: false }, error => {
    if (error && wifiRequestId === id) finishWifiRequest('Không gửi được yêu cầu đổi Wi-Fi.');
  });
});

function handleMqttMessage(topic, payload, packet) {
  let data;
  try { data = JSON.parse(payload.toString()); }
  catch { return; }
  if (!data || typeof data !== 'object') return;

  switch (topic) {
    case topics.status:
      if (data.status === 'offline') {
        espReportedOffline = true;
        lastHeartbeat = null;
        renderConnection();
      }
      break;
    case topics.heartbeat:
      // Retained status can survive an ESP or broker restart. A fresh heartbeat confirms Wi-Fi.
      if (packet.retain || typeof data.ip !== 'string' || !data.ip || data.ip === '0.0.0.0') break;
      espReportedOffline = false;
      const wifiNonce = Number.isInteger(data.wifi_nonce) && data.wifi_nonce > 0 && data.wifi_nonce <= 0xffffffff
        ? data.wifi_nonce : 0;
      lastHeartbeat = { ip: data.ip, ssid: decodeSsid(data.ssid_hex), wifiNonce, receivedAt: performance.now() };
      if (wifiRequestId && data.wifi_change_id === wifiRequestId) {
        if (data.wifi_change_status === 'saved') {
          finishWifiRequest('ESP32 đã kết nối và lưu Wi-Fi mới.');
        } else if (data.wifi_change_status === 'failed') {
          finishWifiRequest('Đổi Wi-Fi thất bại. ESP32 đã giữ lại cấu hình Wi-Fi cũ.');
        }
      }
      renderConnection();
      break;
    case topics.slots:
      if (!Array.isArray(data.slots) || data.slots.length !== 4 ||
          !data.slots.every(value => [0, 1, true, false].includes(value))) break;
      slots = data.slots;
      if (online) {
        renderParking();
        renderConnection();
      }
      break;
    case topics.barrier:
      if (!['OPEN', 'CLOSE', 'UNKNOWN'].includes(data.state)) break;
      barrier = data.state;
      renderBarrier();
      break;
    case topics.event:
      if (!packet.retain) recordParkingEvent(data);
      break;
    case historyResultTopic:
      if (!packet.retain) acceptHistoryResult(data);
      break;
    case topics.gateAck:
      if (!packet.retain && gateRequestId && data.id === gateRequestId && data.status === 'received') {
        finishGateRequest('Uno đã nhận lệnh mở.');
      }
      break;
  }
}

gateButton.addEventListener('click', () => {
  renderConnection();
  if (gateButton.disabled) return;
  const id = 1 + Math.floor(Math.random() * 0x7fffffff);
  gateRequestId = id;
  gateFeedback.textContent = 'Đang chờ Uno xác nhận…';
  updateGateButton();
  gateTimeout = setTimeout(() => finishGateRequest('Chưa nhận xác nhận từ Uno. Kiểm tra quyền gửi lệnh MQTT.'), 6000);
  mqttClient.publish(gateCommandTopic, JSON.stringify({ command: 'OPEN', id }), { qos: 0, retain: false }, error => {
    if (error && gateRequestId === id) finishGateRequest('Không gửi được lệnh mở thanh chắn.');
  });
});

trafficRange.addEventListener('change', () => {
  trafficRangeHours = Number(trafficRange.value);
  drawTraffic();
});

function drawTraffic() {
  if (!trafficContext) return;
  const { width, height } = trafficCanvas.getBoundingClientRect();
  if (width <= 45 || height <= 24) return;

  const context = trafficContext;
  const scale = Math.min(window.devicePixelRatio || 1, 2);
  trafficCanvas.width = Math.round(width * scale);
  trafficCanvas.height = Math.round(height * scale);
  context.setTransform(scale, 0, 0, scale, 0, 0);

  const endHour = traffic ? Math.max(plottedHour, traffic.lastEventHour) : 0;
  const startHour = traffic
    ? Math.max(0, endHour - trafficRangeHours + 1)
    : 0;
  const visibleArrivals = traffic?.hasEvents
    ? traffic.arrivals.slice(startHour, endHour + 1)
    : [];
  const visibleDepartures = traffic?.hasEvents
    ? traffic.departures.slice(startHour, endHour + 1)
    : [];
  const combined = visibleArrivals.map((value, index) => value + (visibleDepartures[index] || 0));

  if (traffic?.hasEvents) {
    const minimum = combined.length ? Math.min(...combined) : 0;
    const maximum = combined.length ? Math.max(...combined) : 0;
    const average = combined.length
      ? combined.reduce((sum, value) => sum + value, 0) / combined.length
      : 0;
    trafficMinimum.textContent = `${minimum} lượt`;
    trafficMaximum.textContent = `${maximum} lượt`;
    trafficAverage.textContent = `${average.toFixed(1)} lượt`;
  } else {
    trafficMinimum.textContent = '–';
    trafficMaximum.textContent = '–';
    trafficAverage.textContent = '–';
  }

  const peak = combined.length ? Math.max(...combined) : 0;
  const step = Math.max(1, Math.ceil(peak / 3));
  const left = 27;
  const right = width - 16;
  const top = 9;
  const bottom = height - 22;
  const span = Math.max(1, endHour - startHour);
  const x = hour => left + (right - left) * (hour - startHour) / span;
  const y = count => bottom - (bottom - top) * count / (3 * step);
  const colors = getComputedStyle(trafficCanvas);

  context.font = '11px system-ui, sans-serif';
  context.fillStyle = colors.getPropertyValue('--muted').trim();
  context.strokeStyle = colors.getPropertyValue('--rule').trim();
  context.textAlign = 'right';
  context.textBaseline = 'middle';
  for (let tick = 0; tick <= 3; tick++) {
    const count = tick * step;
    const position = y(count);
    context.fillText(count, left - 6, position);
    context.beginPath();
    context.moveTo(left, position);
    context.lineTo(right, position);
    context.stroke();
  }

  context.textAlign = 'center';
  context.textBaseline = 'bottom';
  const labelStep = span > 12 ? 6 : span > 6 ? 3 : 2;
  for (let hour = startHour; hour <= endHour; hour += labelStep) {
    const position = x(hour);
    context.beginPath();
    context.moveTo(position, top);
    context.lineTo(position, bottom);
    context.stroke();
    context.fillText(`${String(hour).padStart(2, '0')}h`, position, height - 2);
  }
  if (endHour >= startHour && endHour % labelStep !== 0) {
    context.fillText(`${String(endHour).padStart(2, '0')}h`, x(endHour), height - 2);
  }

  if (!traffic?.hasEvents) return;

  function drawSeries(counts, color) {
    context.strokeStyle = color;
    context.fillStyle = color;
    context.lineWidth = 2;
    context.lineJoin = 'round';
    context.lineCap = 'round';
    context.beginPath();
    context.moveTo(x(startHour), y(counts[0] || 0));
    for (let index = 1; index < counts.length; index++) {
      const hour = startHour + index;
      context.lineTo(x(hour), y(counts[index]));
    }
    context.stroke();

    for (let index = 0; index < counts.length; index++) {
      if (counts[index] === 0 && startHour + index !== endHour) continue;
      context.beginPath();
      context.arc(x(startHour + index), y(counts[index]), 2.5, 0, 2 * Math.PI);
      context.fill();
    }
  }

  drawSeries(visibleArrivals, colors.getPropertyValue('--arrivals').trim());
  drawSeries(visibleDepartures, colors.getPropertyValue('--departures').trim());
}

function updateTrafficHour() {
  if (!traffic) return;
  const currentHour = Math.floor((Date.now() / 1000 - traffic.dayStart) / secondsPerHour);
  const hour = Math.min(hoursPerDay - 1, Math.max(currentHour, traffic.lastEventHour));
  if (hour !== plottedHour) {
    plottedHour = hour;
    drawTraffic();
  }
}

function ticketTraffic(tickets, dayStart) {
  const arrivals = Array(hoursPerDay).fill(0);
  const departures = Array(hoursPerDay).fill(0);
  for (const ticket of tickets) {
    const arrivedHour = Math.floor((ticket.entered - dayStart) / secondsPerHour);
    if (arrivedHour >= 0 && arrivedHour < hoursPerDay) {
      arrivals[arrivedHour]++;
    }
    const departedHour = Math.floor((ticket.exited - dayStart) / secondsPerHour);
    if (ticket.exited && departedHour >= 0 && departedHour < hoursPerDay) {
      departures[departedHour]++;
    }
  }
  return { arrivals, departures };
}

function displayTraffic({ arrivals, departures }, dayStart) {
  const totalArrivals = arrivals.reduce((sum, count) => sum + count, 0);
  const totalDepartures = departures.reduce((sum, count) => sum + count, 0);
  const lastEventHour = Math.max(0, arrivals.findLastIndex(Boolean), departures.findLastIndex(Boolean));
  const hasEvents = totalArrivals + totalDepartures > 0;
  traffic = { dayStart, arrivals, departures, lastEventHour, hasEvents };
  plottedHour = -1;
  arrivalCount.textContent = totalArrivals;
  departureCount.textContent = totalDepartures;
  trafficMessage.hidden = Boolean(trafficContext && hasEvents);
  trafficMessage.textContent = hasEvents
    ? 'Không hiển thị được biểu đồ trên trình duyệt này.' : 'Chưa ghi nhận lượt xe trong ngày.';
  updateTrafficHour();
}

function dayStartVietnam() {
  const now = Math.floor(Date.now() / 1000);
  return Math.floor((now + vietnamOffsetSeconds) / secondsPerDay) * secondsPerDay - vietnamOffsetSeconds;
}

function vietnamDate() {
  return new Date((dayStartVietnam() + vietnamOffsetSeconds) * 1000).toISOString().slice(0, 10);
}

function loadHistory(url, username) {
  historyKey = 'parking.history.v1/' + JSON.stringify([url, username]);
  tickets.clear();
  historyWarning.hidden = true;
  try {
    const saved = JSON.parse(localStorage.getItem(historyKey) || '[]');
    for (const ticket of saved.slice(-historyLimit)) {
      if (!ticket || typeof ticket.uid !== 'string' || !Number.isSafeInteger(ticket.entered) ||
          !Number.isSafeInteger(ticket.exited) || !Number.isFinite(ticket.amount)) continue;
      tickets.set(ticket.uid + '/' + ticket.entered, ticket);
    }
  } catch {
    historyWarning.hidden = false;
  }
  displayHistory();
}

function parseEventTime(value, fallback) {
  if (typeof value !== 'string' || !/^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}$/.test(value)) return fallback;
  const parsed = Date.parse(value.replace(' ', 'T') + '+07:00') / 1000;
  return Number.isFinite(parsed) ? parsed : fallback;
}

function recordParkingEvent(data) {
  if (typeof data.uid !== 'string' || !/^(?:[\dA-F]{8}|[\dA-F]{14}|[\dA-F]{20})$/.test(data.uid) ||
      !['IN', 'OUT'].includes(data.event)) return;

  const now = Math.floor(Date.now() / 1000);
  const duration = Number.isSafeInteger(data.duration_sec) ? Math.min(now, Math.max(0, data.duration_sec)) : 0;
  let entered;
  let exited = 0;
  let amount = 0;
  if (data.event === 'IN') {
    entered = parseEventTime(data.time_in, now);
    if (tickets.has(data.uid + '/' + entered)) return;
  } else {
    exited = parseEventTime(data.time_out, now);
    const openTicket = [...tickets.values()].reverse().find(ticket =>
      ticket.uid === data.uid && !ticket.exited && ticket.entered <= exited);
    entered = openTicket?.entered ?? Math.min(exited, parseEventTime(data.time_in, exited - duration));
    amount = Math.max(1, Math.ceil((duration || exited - entered) / secondsPerHour)) * hourlyFee;
  }
  const key = data.uid + '/' + entered;
  tickets.delete(key);
  tickets.set(key, { uid: data.uid, entered, exited, amount });
  if (tickets.size > historyLimit) tickets.delete(tickets.keys().next().value);
  try {
    localStorage.setItem(historyKey, JSON.stringify([...tickets.values()]));
    historyWarning.hidden = true;
  } catch {
    historyWarning.hidden = false;
  }
  displayHistory();
  if (historySubscribed) {
    clearTimeout(historyRefreshTimer);
    historyRefreshTimer = setTimeout(requestHistory, 500);
  }
}

function cancelHistoryRequest() {
  clearTimeout(historyRequestTimer);
  historyRequestId = '';
}

function requestHistory() {
  cancelHistoryRequest();
  historyNotice = '';
  if (!historySubscribed || !mqttClient?.connected) {
    displayHistory();
    return;
  }
  const id = Array.from(crypto.getRandomValues(new Uint8Array(16)), byte => byte.toString(16).padStart(2, '0')).join('');
  historyRequestId = id;
  historyRequestTimer = setTimeout(() => historyFailed(id, 'Chưa nhận được dữ liệu SQLite.'), 7000);
  displayHistory();
  mqttClient.publish(historyQueryTopic, JSON.stringify({ id, ...historyFilter, limit: historyPageSize }), { qos: 0, retain: false }, error => {
    if (error) historyFailed(id, 'Không gửi được truy vấn SQLite.');
  });
}

function historyFailed(id, message) {
  if (historyRequestId !== id) return;
  cancelHistoryRequest();
  databaseHistory = null;
  historyNotice = message;
  displayHistory();
}

function acceptHistoryResult(result) {
  if (!historyRequestId || result.id !== historyRequestId) return;
  if (result.error) {
    historyFailed(result.id, 'Không truy vấn được SQLite.');
    return;
  }
  const validCounts = counts => Array.isArray(counts) && counts.length === hoursPerDay &&
    counts.every(count => Number.isSafeInteger(count) && count >= 0);
  const validTimestamp = value => Number.isSafeInteger(value) && value >= 0 && value < 253402300800;
  if (result.day !== historyFilter.day || !Number.isSafeInteger(result.offset) || result.offset < 0 ||
      !Number.isSafeInteger(result.total) || result.total < 0 || !Array.isArray(result.rows) ||
      result.rows.length > historyPageSize || !validCounts(result.arrivals) || !validCounts(result.departures) ||
      !result.rows.every(row => row && typeof row.uid === 'string' && validTimestamp(row.entered) &&
        validTimestamp(row.exited) && Number.isSafeInteger(row.amount) && row.amount >= 0)) {
    historyFailed(result.id, 'SQLite gửi kết quả không hợp lệ.');
    return;
  }
  cancelHistoryRequest();
  historyFilter.offset = result.offset;
  databaseHistory = result;
  displayHistory();
}

function updateHistoryFilter(day, uid, offset = 0) {
  databaseHistory = null;
  historyFilter = { day, uid, offset };
  requestHistory();
}

historyForm.addEventListener('submit', event => {
  event.preventDefault();
  updateHistoryFilter(historyDate.value, historyUid.value.trim().toUpperCase());
});
historyPrev.addEventListener('click', () => {
  updateHistoryFilter(historyFilter.day, historyFilter.uid, Math.max(0, historyFilter.offset - historyPageSize));
});
historyNext.addEventListener('click', () => {
  updateHistoryFilter(historyFilter.day, historyFilter.uid, historyFilter.offset + historyPageSize);
});

function displayHistory() {
  const dayStart = Date.parse(historyFilter.day + 'T00:00:00+07:00') / 1000;
  const dayEnd = dayStart + secondsPerDay;
  const localTickets = [...tickets.values()]
    .filter(ticket => ticket.uid.startsWith(historyFilter.uid) && ticket.entered < dayEnd && (!ticket.exited || ticket.exited >= dayStart))
    .sort((a, b) => (b.exited || b.entered) - (a.exited || a.entered));
  displayTraffic(databaseHistory ?? ticketTraffic(localTickets, dayStart), dayStart);
  const total = databaseHistory?.total ?? localTickets.length;
  const lastOffset = total ? Math.floor((total - 1) / historyPageSize) * historyPageSize : 0;
  // Keep the requested offset while a database page is loading.
  const offset = Math.min(historyFilter.offset, lastOffset);
  const visibleTickets = databaseHistory?.rows ?? localTickets.slice(offset, offset + historyPageSize);

  const rows = document.createDocumentFragment();
  for (const [index, ticket] of visibleTickets.entries()) {
    const row = document.createElement('tr');
    const values = [
      offset + index + 1,
      ticket.uid,
      timeFormat.format(ticket.entered * 1000),
      ticket.exited ? timeFormat.format(ticket.exited * 1000) : 'Đang gửi',
      ticket.exited ? moneyFormat.format(ticket.amount) : '–'
    ];
    for (const text of values) {
      row.insertCell().textContent = text;
    }
    rows.append(row);
  }
  historyRows.replaceChildren(rows);
  const date = dateFormat.format(dayStart * 1000);
  const summary = total ? `${offset + 1}–${offset + visibleTickets.length} / ${total} vé` : 'Chưa có vé gửi xe';
  historySummary.textContent = `${date} · ${summary} · ${moneyFormat.format(hourlyFee)} mỗi giờ bắt đầu`;
  historySource.textContent = historyRequestId ? 'Đang truy vấn SQLite…' : databaseHistory ? 'Dữ liệu SQLite' :
    (historyNotice ? `${historyNotice} Đang hiển thị dữ liệu trình duyệt.` : 'Dữ liệu trình duyệt');
  historyPages.hidden = total <= historyPageSize && !historyRequestId;
  historyPrev.disabled = Boolean(historyRequestId) || offset === 0;
  historyNext.disabled = Boolean(historyRequestId) || offset >= lastOffset;
  if (!historyRequestId) historyFilter.offset = offset;
}


window.addEventListener('hashchange', showView);
window.addEventListener('resize', drawTraffic);
document.addEventListener('visibilitychange', renderConnection);
setInterval(() => {
  if (online) renderConnection();
  const today = vietnamDate();
  if (today !== historyToday) {
    if (historyFilter.day === historyToday && historyDate.value === historyToday) {
      historyDate.value = today;
      updateHistoryFilter(today, historyFilter.uid);
    }
    historyToday = today;
  }
  updateTrafficHour();
}, 1000);

historyToday = vietnamDate();
historyDate.value = historyFilter.day = historyToday;
displayHistory();
showView();
renderConnection();
startMqtt();
