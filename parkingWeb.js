const statusText = document.getElementById('status');
const parkingStatus = document.getElementById('parking-status');
const total = document.getElementById('total');
const occupied = document.getElementById('occupied');
const free = document.getElementById('free');
const gateButton = document.getElementById('gate-open-button');
const gateFeedback = document.getElementById('gate-feedback');
const historySummary = document.getElementById('history-summary');
const historyWarning = document.getElementById('history-warning');
const historyRows = document.getElementById('history-rows');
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
const wifiPassword = document.getElementById('wifi-password');
const wifiStatus = document.getElementById('wifi-status');
const wifiNetwork = document.getElementById('wifi-network');
const wifiAddress = document.getElementById('wifi-address');
const wifiAccess = document.getElementById('wifi-access');
const wifiFeedback = document.getElementById('wifi-feedback');
const hoursPerDay = 24;
const secondsPerHour = 3600;
const secondsPerDay = hoursPerDay * secondsPerHour;
const dateFormat = new Intl.DateTimeFormat('vi-VN', {
  timeZone: 'Asia/Ho_Chi_Minh', dateStyle: 'full'
});
const timeFormat = new Intl.DateTimeFormat('vi-VN', {
  timeZone: 'Asia/Ho_Chi_Minh', hourCycle: 'h23',
  day: '2-digit', month: '2-digit', year: 'numeric',
  hour: '2-digit', minute: '2-digit', second: '2-digit'
});
const moneyFormat = new Intl.NumberFormat('vi-VN', { style: 'currency', currency: 'VND' });
let loadedHistory = '';
let traffic = null;
let plottedHour = -1;
let gateAvailable = false;
let deviceGatePending = false;
let sendingGateRequest = false;
let gateRequestId = 0;
let gateWaitUntil = 0;
let trafficRangeHours = 24;
let readingWifiSettings = false;
let sendingWifiSettings = false;
let wifiSubmission = 0;

function setWifiStatus(message) {
  if (wifiStatus.textContent !== message) wifiStatus.textContent = message;
}

async function wifiRequest(options) {
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), 5000);
  try {
    const response = await fetch('/api/wifi', { cache: 'no-store', signal: controller.signal, ...options });
    return { status: response.status, text: await response.text() };
  } finally {
    clearTimeout(timeout);
  }
}

async function refreshWifiSettings() {
  if (settings.hidden || readingWifiSettings || sendingWifiSettings) return;
  readingWifiSettings = true;
  const submission = wifiSubmission;
  try {
    const response = await wifiRequest();
    if (submission !== wifiSubmission) return;
    if (response.status === 404) {
      wifiFields.disabled = true;
      setWifiStatus('Cập nhật chương trình ESP32 để sử dụng cài đặt Wi-Fi.');
      return;
    }
    if (response.status !== 200) throw new Error(response.status);
    const data = JSON.parse(response.text);
    wifiNetwork.textContent = data.ssid || 'Chưa lưu mạng Wi-Fi';
    wifiAddress.textContent = data.ip || '–';
    wifiAccess.hidden = data.viaAccessPoint ?? data.canConfigure;
    wifiFields.disabled = !data.canConfigure || data.state === 'connecting';

    if (data.viaAccessPoint === undefined && !data.canConfigure) {
      setWifiStatus('Cập nhật chương trình ESP32 để đổi Wi-Fi qua địa chỉ IP của router.');
    } else if (data.state === 'connecting') {
      setWifiStatus('Đang thử kết nối Wi-Fi…');
    } else if (data.state === 'failed') {
      setWifiStatus('Kết nối không thành công. Kiểm tra tên Wi-Fi và mật khẩu.');
    } else if (data.state === 'storage_error') {
      setWifiStatus('Không lưu được cấu hình Wi-Fi vào bộ nhớ ESP32.');
    } else {
      setWifiStatus(data.ip ? 'Đã kết nối Wi-Fi' : 'Chưa kết nối Wi-Fi');
    }
  } catch {
    if (submission !== wifiSubmission) return;
    wifiFields.disabled = true;
    setWifiStatus('Chưa đọc được ESP32. Hãy kiểm tra kết nối Wi-Fi.');
  } finally {
    readingWifiSettings = false;
  }
}

wifiForm.addEventListener('submit', async event => {
  event.preventDefault();
  if (wifiFields.disabled) return;
  const body = new URLSearchParams(new FormData(wifiForm));
  wifiSubmission++;
  sendingWifiSettings = true;
  wifiFields.disabled = true;
  wifiFeedback.textContent = 'Đang gửi cấu hình…';
  try {
    const response = await wifiRequest({ method: 'POST', body });
    if (response.status === 202) {
      wifiPassword.value = '';
      wifiFeedback.textContent = '';
      setWifiStatus('Đang thử kết nối Wi-Fi…');
    } else {
      wifiFeedback.textContent = response.text || 'ESP32 từ chối cấu hình Wi-Fi.';
    }
  } catch {
    wifiFeedback.textContent = 'Chưa nhận được phản hồi. Kiểm tra trạng thái Wi-Fi trước khi gửi lại.';
  } finally {
    sendingWifiSettings = false;
    refreshWifiSettings();
  }
});

function showView() {
  const settingsOpen = window.location.hash === '#settings';
  dashboard.hidden = settingsOpen;
  settings.hidden = !settingsOpen;
  const activeLink = settingsOpen ? settingsLink : dashboardLink;
  const inactiveLink = settingsOpen ? dashboardLink : settingsLink;
  activeLink.setAttribute('aria-current', 'page');
  inactiveLink.removeAttribute('aria-current');
  if (settingsOpen) refreshWifiSettings();
  else drawTraffic();
}

window.addEventListener('hashchange', showView);
setInterval(refreshWifiSettings, 1500);

function updateStatus(online, parkingMessage) {
  const connectionMessage = online ? 'Online' : 'Offline';
  if (statusText.textContent !== connectionMessage) {
    statusText.dataset.state = online ? 'online' : 'offline';
    statusText.textContent = connectionMessage;
  }
  if (parkingStatus.textContent !== parkingMessage) parkingStatus.textContent = parkingMessage;
}

function showUnavailable(message) {
  total.textContent = '–';
  occupied.textContent = '–';
  free.textContent = '–';
  updateStatus(false, message);
}

function updateGateButton() {
  gateButton.disabled = !gateAvailable || sendingGateRequest || gateRequestId !== 0 || deviceGatePending;
}

function updateGateControl(data) {
  gateAvailable = Boolean(data?.gateControl);
  deviceGatePending = Boolean(data?.gatePending);
  if (gateRequestId && data?.gateAck === gateRequestId) {
    gateFeedback.textContent = 'Uno đã nhận lệnh mở.';
    gateRequestId = 0;
  } else if (gateRequestId && (data?.gateExpired === gateRequestId || Date.now() >= gateWaitUntil)) {
    gateFeedback.textContent = 'Chưa nhận được xác nhận từ Uno.';
    gateRequestId = 0;
  }
  updateGateButton();
}

gateButton.addEventListener('click', async () => {
  if (gateButton.disabled) return;
  sendingGateRequest = true;
  updateGateButton();
  gateFeedback.textContent = 'Đang gửi lệnh mở…';
  try {
    const response = await fetch('/api/gate/open', { method: 'POST' });
    if (!response.ok) {
      gateFeedback.textContent = await response.text();
      return;
    }
    const data = await response.json();
    if (!Number.isInteger(data.id) || data.id <= 0) throw new Error('Invalid command ID');
    gateRequestId = data.id;
    gateWaitUntil = Date.now() + 6000;
    gateFeedback.textContent = 'Đang chờ Uno xác nhận…';
  } catch {
    gateFeedback.textContent = 'Chưa xác nhận được lệnh mở. Kiểm tra trạng thái thanh chắn.';
  } finally {
    sendingGateRequest = false;
    updateGateButton();
  }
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

function displayTraffic(tickets, dayStart) {
  const arrivals = Array(hoursPerDay).fill(0);
  const departures = Array(hoursPerDay).fill(0);
  let totalArrivals = 0;
  let totalDepartures = 0;
  let lastEventHour = 0;
  for (const ticket of tickets) {
    const arrivedHour = Math.floor((ticket.entered - dayStart) / secondsPerHour);
    if (arrivedHour >= 0 && arrivedHour < hoursPerDay) {
      arrivals[arrivedHour]++;
      totalArrivals++;
      lastEventHour = Math.max(lastEventHour, arrivedHour);
    }
    const departedHour = Math.floor((ticket.exited - dayStart) / secondsPerHour);
    if (ticket.exited && departedHour >= 0 && departedHour < hoursPerDay) {
      departures[departedHour]++;
      totalDepartures++;
      lastEventHour = Math.max(lastEventHour, departedHour);
    }
  }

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

function showHistoryUnavailable(historyText, trafficText) {
  loadedHistory = '';
  historyRows.replaceChildren();
  historySummary.textContent = historyText;
  if (traffic) {
    traffic = null;
    drawTraffic();
  }
  trafficMessage.hidden = false;
  trafficMessage.textContent = trafficText;
  arrivalCount.textContent = '–';
  departureCount.textContent = '–';
  trafficMinimum.textContent = '–';
  trafficMaximum.textContent = '–';
  trafficAverage.textContent = '–';
}

window.addEventListener('resize', drawTraffic);

function displayHistory(csv, dayStart, hourlyFee) {
  const tickets = new Map();
  for (const line of csv.split('\n')) {
    const fields = /^([0-9A-F]{8}|[0-9A-F]{14}|[0-9A-F]{20}),(\d{10}),(0|\d{10}),(\d+),OK$/.exec(line.trim());
    if (!fields) continue;
    const [, uid, enteredAt, exitedAt, amount] = fields;
    const entered = Number(enteredAt);
    const exited = Number(exitedAt);
    if (exited && exited < entered) continue;
    tickets.set(`${uid}/${enteredAt}`, { uid, entered, exited, amount: Number(amount) });
  }
  displayTraffic(tickets.values(), dayStart);
  const visibleTickets = [...tickets.values()]
    .filter(ticket => !ticket.exited || (ticket.exited >= dayStart && ticket.exited < dayStart + secondsPerDay))
    .sort((a, b) => (b.exited || b.entered) - (a.exited || a.entered));

  const rows = document.createDocumentFragment();
  for (const [index, ticket] of visibleTickets.entries()) {
    const row = document.createElement('tr');
    const values = [
      index + 1,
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
  const summary = visibleTickets.length ? `${visibleTickets.length} vé` : 'Chưa có vé gửi xe';
  historySummary.textContent = `${date} · ${summary} · ${moneyFormat.format(hourlyFee)} mỗi giờ bắt đầu`;
}

async function refreshHistory(data) {
  historyWarning.hidden = !data.historyIncomplete;
  if (data.dayStart === 0) {
    const message = 'Đang đồng bộ giờ từ thiết bị…';
    showHistoryUnavailable(message, message);
    const response = await fetch('/api/time', {
      method: 'POST', body: new URLSearchParams({ epoch: Math.floor(Date.now() / 1000) })
    });
    if (!response.ok) showHistoryUnavailable('Kiểm tra ngày giờ để đồng bộ vé xe.', 'Kiểm tra ngày giờ để đồng bộ thống kê.');
    return;
  }

  const version = `${data.dayStart}/${data.historyVersion}`;
  if (version !== loadedHistory) {
    const response = await fetch('/api/history', { cache: 'no-store' });
    if (!response.ok) throw new Error(response.status);
    displayHistory(await response.text(), data.dayStart, data.hourlyFee);
    loadedHistory = version;
  }
  updateTrafficHour();
}

async function refresh() {
  try {
    const response = await fetch('/api/status', { cache: 'no-store' });
    if (!response.ok) throw new Error(response.status);
    const data = await response.json();
    updateGateControl(data);
    if (data.online) {
      total.textContent = data.total;
      occupied.textContent = data.occupied;
      free.textContent = data.total - data.occupied;
      const full = data.occupied === data.total;
      updateStatus(true, full ? 'Bãi đã đầy' : 'Bãi còn chỗ');
    } else {
      showUnavailable('Đang chờ dữ liệu từ Uno');
    }
    try {
      await refreshHistory(data);
    } catch {
      showHistoryUnavailable('Không tải được vé gửi xe.', 'Không tải được thống kê.');
    }
  } catch {
    updateGateControl(null);
    showUnavailable('Mất kết nối với ESP');
    if (!traffic) showHistoryUnavailable('Không tải được vé gửi xe.', 'Không tải được thống kê.');
    loadedHistory = '';
  } finally {
    setTimeout(refresh, 1000);
  }
}

showView();
refresh();
