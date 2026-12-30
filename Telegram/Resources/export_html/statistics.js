(() => {
'use strict';

const report = JSON.parse(document.getElementById('data').textContent);
const { profileName, labels, theme, series, hours, account, palette, stickerSeries, stickerMonthly, stickerHistoryComplete, exchanges, direct, writing, language } = report;
let { profileAvatar } = report;
const root = document.documentElement;
const main = document.querySelector('main');
const number = new Intl.NumberFormat().format;
const dayMs = 86400000;
const day = iso => Date.parse(iso) / dayMs;
const iso = n => new Date(n * dayMs).toISOString().slice(0, 10);
const date = (n, options = { dateStyle: 'medium' }) =>
	new Date(n * dayMs).toLocaleDateString(undefined, { ...options, timeZone: 'UTC' });
const today = new Date();
const year = today.getFullYear();
const periods = ['yearly', 'monthly', 'weekly', 'daily'];
const daily = new Map();
const requested = new Set();
const invoke = window.external && typeof window.external.invoke === 'function'
	? data => window.external.invoke(JSON.stringify(data))
	: null;
const systemTheme = matchMedia('(prefers-color-scheme: dark)');
if (invoke) root.classList.toggle('dark', theme.dark);
const photos = invoke && new IntersectionObserver(entries => {
	const indices = new Set();
	for (const { target, isIntersecting } of entries) {
		if (!isIntersecting) continue;
		photos.unobserve(target);
		const index = Number(target.dataset.photo);
		if (!requested.has(index)) indices.add(index);
	}
	if (indices.size) {
		for (const index of indices) requested.add(index);
		invoke([...indices]);
	}
});
window.updateAvatars = updates => {
	for (const [index, src] of Object.entries(updates)) {
		series[index].avatar = src;
		for (const img of document.querySelectorAll('img[data-photo="' + index + '"]')) {
			img.src = src;
			img.hidden = false;
		}
	}
};
window.updateSeriesColors = updates => {
	for (const [index, colors] of Object.entries(updates)) {
		Object.assign(series[index], colors);
		root.style.setProperty('--peer-' + index, colors.color);
	}
	drawEditor();
};

for (const [index, peer] of series.entries()) {
	peer.index = index;
	peer.total = peer.days.reduce((n, d) => n + d[1], 0);
	peer.sent = peer.days.reduce((n, d) => n + d[2], 0);
	root.style.setProperty('--peer-' + index, peer.color);
	for (const row of peer.days) {
		const n = row[0] = day(row[0]);
		const counts = daily.get(n) || [0, 0];
		counts[0] += row[1];
		counts[1] += row[2];
		daily.set(n, counts);
	}
}
if (!daily.size) return;
if (invoke && account) {
	const pending = series.filter(peer => peer.hasPhoto && !peer.avatar)
		.sort((a, b) => b.total - a.total).slice(0, 100);
	for (const peer of pending) requested.add(peer.index);
	if (pending.length) invoke([...requested]);
}
const first = Math.min(...daily.keys());
const last = Math.max(...daily.keys());

function add(parent, tag, text, cls) {
	const el = document.createElement(tag);
	if (text != null) el.textContent = text;
	if (cls) el.className = cls;
	parent.append(el);
	return el;
}
function button(parent, text, action, label) {
	const el = add(parent, 'button', text);
	el.onclick = action;
	if (label) el.setAttribute('aria-label', label);
	return el;
}
const iconPaths = {
	moon: 'M20 14A9 9 0 0 1 10 3a9 9 0 1 0 10 11Z',
	sun: 'M17 12a5 5 0 1 1-10 0 5 5 0 0 1 10 0M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1 1m12 12 1 1M5 19l1-1M18 6l1-1',
	recap: 'M12 2l2.7 7.3L22 12l-7.3 2.7L12 22l-2.7-7.3L2 12l7.3-2.7Z',
	messages: 'M4 20V10h3v10zM11 20V4h3v16zM18 20v-7h3v7z',
	activity: 'M4 5h16v16H4zM4 10h16M8 3v4m8-4v4M8 14h2m4 0h2m-8 3h2',
	people: 'M14 8a4 4 0 1 1-8 0 4 4 0 0 1 8 0M3 20v-2q0-4 7-4t7 4v2M17 5q5 3 0 6m2 3q3 1 3 5',
	conversations: 'M3 4h18v13H10l-6 4v-4H3zM7 9h10M7 13h6',
	stickers: 'M21 12a9 9 0 1 0-9 9h2l7-7zM14 21v-7h7M8 10h.2M15 10h.2M8 14q2 2 4 1',
	media: 'M3 4h18v16H3zM3 17l6-6 5 5 3-3 4 4M15 8a1 1 0 1 0 2 0 1 1 0 0 0-2 0',
	words: 'M3 18l6-14 6 14M5 14h8m7 4V9m0 2q-5-4-5 3t5 2',
	records: 'M6 3h12v5q0 7-6 7T6 8zM6 5H2q0 7 5 7m11-7h4q0 7-5 7M12 15v5M7 21h10',
	more: 'M12 5h.01M12 12h.01M12 19h.01',
	export: 'M12 3v12m-5-5 5 5 5-5M4 15v6h16v-6',
};
function icon(parent, key) {
	const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
	const path = document.createElementNS(svg.namespaceURI, 'path');
	path.setAttribute('d', iconPaths[key]);
	svg.setAttribute('viewBox', '0 0 24 24');
	svg.setAttribute('aria-hidden', 'true');
	svg.append(path);
	parent.prepend(svg);
}
function segments(parent, label, keys, value, change) {
	const group = add(parent, 'div', null, 'segments');
	group.setAttribute('role', 'group');
	group.setAttribute('aria-label', label);
	const controls = keys.map(key => button(group, labels[key] || key, () => {
		set(key);
		change();
	}));
	function set(next) {
		value = next;
		controls.forEach((item, index) => item.setAttribute('aria-pressed', keys[index] === value));
	}
	set(value);
	return {
		get value() { return value; },
		set value(next) { set(next); },
		set hidden(flag) { group.hidden = flag; },
	};
}
function select(parent, label, options, value, change) {
	const el = add(parent, 'select');
	el.setAttribute('aria-label', label);
	for (const key of options) {
		el.add(new Option(labels[key] || key, key));
	}
	el.value = value;
	el.onchange = () => change(el.value);
	return el;
}
function row(parent, name, value) {
	const line = add(parent, 'div', null, 'row');
	if (typeof name === 'string') add(line, 'span', name);
	else identity(line, name);
	add(line, 'b', value);
}
function paint(el, peer) {
	el.style.backgroundColor = peer.index == null
		? peer.color
		: 'var(--peer-' + peer.index + ', ' + peer.color + ')';
}
function identity(parent, peer, subtitle) {
	const person = add(parent, 'span', null, 'identity');
	person.style.setProperty('--ink', peer.index == null ? peer.color : 'var(--peer-' + peer.index + ')');
	const portrait = add(person, 'span', null, 'portrait');
	portrait.setAttribute('aria-hidden', 'true');
	add(portrait, 'span', peer.name.trim().split(/\s+/).slice(0, 2).map(p => Array.from(p)[0]).join('').toUpperCase());
	const source = series[peer.index];
	if (source && (source.hasPhoto || source.avatar)) {
		const img = add(portrait, 'img');
		img.alt = '';
		img.dataset.photo = peer.index;
		img.hidden = !source.avatar;
		img.onerror = () => { img.hidden = true; };
		if (source.avatar) img.src = source.avatar;
		else if (!requested.has(peer.index)) photos?.observe(img.parentElement);
		portrait.dataset.photo = peer.index;
	}
	const text = add(person, 'span');
	add(text, 'strong', peer.name);
	if (subtitle) add(text, 'small', subtitle);
	return person;
}
function peerPicker(parent, label, change) {
	const trigger = button(parent, label, () => {
		const dialog = add(document.body, 'dialog', null, 'peer-picker');
		dialog.setAttribute('aria-label', label);
		const head = add(dialog, 'div', null, 'row');
		const search = add(head, 'input');
		search.type = 'search';
		search.placeholder = label;
		search.setAttribute('aria-label', label);
		button(head, '×', () => dialog.close(), labels.close);
		const list = add(dialog, 'div');
		const render = () => {
			list.replaceChildren();
			const query = search.value.toLocaleLowerCase().trim();
			peers.forEach((peer, i) => {
				if (!(peer?.name || label).toLocaleLowerCase().includes(query)) return;
				const item = button(list, '', () => {
					dialog.close();
					change(i);
				});
				if (peer) identity(item, peer);
				else item.textContent = label;
			});
		};
		search.oninput = render;
		dialog.onclose = () => dialog.remove();
		render();
		dialog.showModal();
	}, label);
	trigger.className = 'peer-trigger';
	let peers;
	return (items, current) => {
		peers = items;
		trigger.textContent = '';
		if (current) identity(trigger, current);
		else trigger.textContent = label;
	};
}
function bucket(n, unit) {
	const d = new Date(n * dayMs);
	switch (unit) {
	case 'yearly': return Date.UTC(d.getUTCFullYear(), 0) / dayMs;
	case 'monthly': return Date.UTC(d.getUTCFullYear(), d.getUTCMonth()) / dayMs;
	case 'weekly': return n - (d.getUTCDay() + 6) % 7;
	default: return n;
	}
}
function advance(n, unit, step) {
	const d = new Date(n * dayMs);
	if (unit === 'yearly') return Date.UTC(d.getUTCFullYear() + step, 0) / dayMs;
	if (unit === 'monthly') return Date.UTC(d.getUTCFullYear(), d.getUTCMonth() + step) / dayMs;
	return n + step * (unit === 'weekly' ? 7 : 1);
}
function streak(mutual) {
	let best = 0, length = 0;
	for (let n = first; n <= last; ++n) {
		const [total, sent] = daily.get(n) || [0, 0];
		length = (mutual ? sent && total > sent : total) ? length + 1 : 0;
		best = Math.max(best, length);
	}
	return number(best);
}

const title = main.querySelector('h1');
const summary = main.querySelector('table');
const notes = [...main.querySelectorAll(':scope > p')];
const header = document.createElement('header');
title.before(header);
header.append(title);
if (series[report.chatIndex]) {
	title.replaceChildren();
	identity(title, series[report.chatIndex]);
} else if (account) {
	const owner = add(title, 'span', null, 'portrait owner');
	title.prepend(owner);
	add(owner, 'span', Array.from(profileName)[0]);
	const img = add(owner, 'img');
	img.alt = '';
	img.hidden = !profileAvatar;
	if (profileAvatar) img.src = profileAvatar;
}
if (invoke) {
	if (account) {
		const peers = series.filter(peer => peer.days.length);
		const scope = peerPicker(header, labels.chat, i => invoke({ action: 'chat', index: peers[i].index }));
		scope(peers);
	} else {
		button(header, labels.account, () => invoke({ action: 'account' }));
	}
	const actions = add(header, 'div', null, 'report-actions');
	const save = button(actions, labels.export, () => invoke({ action: 'export' }));
	save.className = 'export';
	icon(save, 'export');
	const more = button(actions, '', () => {
		const rect = more.getBoundingClientRect();
		invoke({ action: 'menu', x: rect.right / innerWidth, y: rect.bottom / innerHeight });
	}, labels.more);
	more.title = labels.more;
	more.setAttribute('aria-haspopup', 'menu');
	icon(more, 'more');
} else {
	const toggle = button(header, '', () => {
		systemTheme.onchange = null;
		setDark(!root.classList.contains('dark'));
	}, labels.nightMode);
	toggle.className = 'theme-toggle';
	toggle.title = labels.nightMode;
	function setDark(dark) {
		root.classList.toggle('dark', dark);
		toggle.setAttribute('aria-pressed', dark);
		toggle.replaceChildren();
		icon(toggle, dark ? 'sun' : 'moon');
	}
	systemTheme.onchange = event => setDark(event.matches);
	setDark(systemTheme.matches);
}
const shell = add(main, 'div', null, 'shell');
const info = add(main, 'details', null, 'report-info');
add(info, 'summary', labels.overview + ' · ' + date(first) + ' – ' + date(last));
for (const note of notes) {
	if (note.classList.contains('scan-problem')) continue;
	if (note === notes.at(-1)) main.append(note);
	else info.append(note);
}
const nav = add(shell, 'nav');
const content = add(shell, 'div', null, 'content');
const recap = add(content, 'section');
const graph = document.createElement('div');
graph.className = 'message-graph';
const overview = add(content, 'section');
const activity = document.getElementById('activity');
const records = add(content, 'section');
const people = document.getElementById('people');
const words = add(content, 'section');
const conversations = add(content, 'section');
people.replaceChildren();
function ranking(parent, heading, metric, subtitle) {
	const ordered = series.filter(p => p[metric]).sort((a, b) => b[metric] - a[metric]);
	if (!ordered.length) return;
	const panel = add(parent, 'div', null, 'ranking');
	add(panel, 'h2', heading);
	if (subtitle) add(panel, 'p', subtitle);
	for (const peer of ordered.slice(0, 10)) {
		const line = invoke && account
			? button(panel, '', () => invoke({ action: 'chat', index: peer.index }))
			: add(panel, 'div');
		line.className = 'rank-line';
		const caption = metric === 'span'
			? date(peer.days[0][0]) + ' – ' + date(peer.days.at(-1)[0])
			: labels.sent + ' ' + number(peer.sent) + ' · ' + labels.received + ' ' + number(peer.total - peer.sent);
		const person = identity(line, peer);
		const text = person.lastChild;
		add(text, 'b', number(peer[metric]));
		const track = add(text, 'span', null, 'track');
		add(track, 'i').style.width = 100 * peer[metric] / ordered[0][metric] + '%';
		add(text, 'small', caption);
	}
}
if (account) {
	for (const p of series) {
		if (p.days.length) p.span = p.days.at(-1)[0] - p.days[0][0] + 1;
	}
	ranking(conversations, labels.longest, 'span', labels.span);
	ranking(people, labels.volume, 'total');
	ranking(people, labels.outgoing, 'sent');
} else {
	ranking(people, labels.senders, 'total');
}
const sections = { recap, messages: overview, activity, people,
	...(account ? { conversations } : {}),
	stickers: document.getElementById('stickers'), media: document.getElementById('media'), words, records };
add(words, 'h2', labels.words);
if (language) {
	const categories = ['words', 'phrases', 'emojis'];
	const controls = add(words, 'div', null, 'segments');
	const ranking = add(words, 'div', null, 'language-ranking');
	const tabs = categories.map((key, index) =>
		button(controls, labels[key], () => drawLanguage(index)));
	function drawLanguage(index) {
		tabs.forEach((tab, i) => tab.setAttribute('aria-pressed', i === index));
		ranking.replaceChildren();
		if (index === 0) add(ranking, 'p', labels.wordFilter);
		if (index === 1) add(ranking, 'p', labels.phraseDefinition);
		const entries = language.rankings[index];
		if (!entries.length) add(ranking, 'p', labels.empty);
		const list = add(ranking, 'ol');
		for (const [term, count] of entries) {
			const item = add(list, 'li');
			row(item, term, number(count));
			const bar = add(item, 'div', null, 'frequency-bar');
			bar.setAttribute('aria-hidden', 'true');
			bar.style.width = 100 * count / entries[0][1] + '%';
		}
	}
	drawLanguage(0);
	if (language.limited) add(words, 'p', labels.languageLimited);
}
add(words, 'h2', labels.writing);
if (writing) {
	if (!writing.complete) add(words, 'p', labels.writingLimited);
	if (writing.count) {
		row(words, labels.avgText, number(Math.round(writing.characters / writing.count)));
		row(words, labels.longestText, number(writing.longest));
		row(words, labels.questions, number(writing.questions));
	} else add(words, 'p', labels.empty);
}
function openTab(key) {
	if (key === 'messages' || key === 'recap') {
		sections[key].append(graph);
		graph.classList.toggle('compact', key === 'recap');
	}
	for (const [name, el] of Object.entries(sections)) {
		el.hidden = name !== key;
	}
	for (const tab of nav.children) tab.setAttribute('aria-pressed', tab.dataset.key === key);
}
for (const [key, section] of Object.entries(sections)) {
	content.append(section);
	const tab = button(nav, labels[key], () => openTab(key));
	tab.dataset.key = key;
	icon(tab, key);
}
const story = add(recap, 'div', null, 'story');
const activeDays = [...daily.values()];
const sentTotal = activeDays.reduce((sum, counts) => sum + counts[1], 0);
const recvTotal = activeDays.reduce((sum, counts) => sum + counts[0] - counts[1], 0);
const firstPeer = series.reduce((a, b) => a.total >= b.total ? a : b);
const slides = [
	[labels.messages, number(sentTotal + recvTotal), labels.sent + ' ' + number(sentTotal)
		+ ' · ' + labels.received + ' ' + number(recvTotal), 'messages'],
	[labels.activity, number(daily.size), labels.activeDays, 'activity'],
	[account ? labels.byChat : labels.bySender, firstPeer.name, '', 'people'],
	[labels.records, streak(false), labels.streak, 'records'],
];
let slide = 0;
function drawStory() {
	story.replaceChildren();
	const steps = add(story, 'div', null, 'story-steps');
	slides.forEach(([label], i) => {
		const step = button(steps, '', () => { slide = i; drawStory(); }, label);
		step.setAttribute('aria-pressed', i === slide);
	});
	const [label, value, caption, section] = slides[slide];
	const portrait = add(story, 'div', null, 'recap-avatar');
	portrait.setAttribute('aria-hidden', 'true');
	add(portrait, 'span', (profileName || title.textContent).trim().split(/\s+/)
		.slice(0, 2).map(part => Array.from(part)[0]).join('').toUpperCase());
	const photo = add(portrait, 'img');
	photo.hidden = true;
	photo.alt = '';
	photo.onload = () => { photo.hidden = false; };
	photo.onerror = () => { photo.hidden = true; };
	if (profileAvatar) photo.src = profileAvatar;
	add(story, 'small', label);
	if (section === 'people') identity(story, firstPeer, number(firstPeer.total) + ' · ' + labels.messages);
	else add(story, 'h2', value);
	if (caption) add(story, 'p', caption);
	button(story, labels[section] + ' ›', () => openTab(section));
}
window.updateProfileAvatar = source => {
	profileAvatar = source;
	const owner = title.querySelector('.owner img');
	if (owner) {
		owner.src = source;
		owner.hidden = false;
	}
	story.querySelector('.recap-avatar img').src = source;
};
drawStory();
recap.append(summary);
overview.prepend(summary.cloneNode(true));
openTab('recap');

const chartTitle = add(graph, 'div', null, 'row');
add(chartTitle, 'h2', account ? labels.byChat : labels.bySender);
button(chartTitle, labels.messages + ' ›', () => openTab('messages'));
const filters = add(graph, 'div', null, 'controls');
const hasSent = series.some(p => p.days.some(d => d[2]));
const direction = segments(filters, labels.direction, ['sent', 'received', 'both'], account && hasSent ? 'sent' : 'both', reset);
const range = select(filters, labels.range, ['range', 'year', 'last', 'rolling', 'custom'], 'range', preset);
const dates = add(graph, 'div', null, 'controls');
function dateInput(n, label) {
	const el = add(dates, 'input');
	el.type = 'date';
	el.setAttribute('aria-label', label);
	el.value = iso(n);
	el.onchange = reset;
	return el;
}
const from = dateInput(first, labels.start);
const to = dateInput(last, labels.end);
dates.hidden = true;
const options = add(graph, 'div', null, 'controls');
const period = segments(options, labels.period, periods, 'monthly', reset);
const top = select(options, labels.top, ['5', '10', '20'], '5', reset);
for (const opt of top.options) opt.textContent = labels.top + ' ' + opt.value;
const person = peerPicker(options, account ? labels.chat : labels.people, i => {
	selected = available[i - 1] || null;
	draw();
});
const display = segments(filters, labels.distribution, ['countMode', '%'], 'countMode', draw);
const pager = add(options, 'div', null, 'pager');
const back = button(pager, '‹', () => { end = Math.max(start, advance(end, unit, -12)); draw(); }, labels.previous);
const caption = add(pager, 'span');
const forward = button(pager, '›', () => { end = Math.min(finish, advance(end, unit, 12)); draw(); }, labels.next);
const plot = add(graph, 'div', null, 'plot');
const detail = add(graph, 'div', null, 'detail');
const legend = add(graph, 'div', null, 'legend');
const colorEditor = add(graph, 'div', null, 'color-editor');
const hiddenPeers = new Set();
let editing = null;

function drawEditor() {
	colorEditor.replaceChildren();
	colorEditor.hidden = !editing;
	if (!editing) return;
	const peer = series[editing.index];
	const heading = add(colorEditor, 'div', null, 'row');
	const name = add(heading, 'div');
	identity(name, peer, labels.chartColor);
	add(name, 'small', labels.colorScope);
	button(heading, '×', () => { editing = null; draw(); }, labels.close);
	const swatches = add(colorEditor, 'div', null, 'swatches');
	const custom = add(swatches, 'input');
	custom.type = 'color';
	custom.value = peer.color;
	custom.setAttribute('aria-label', labels.customColor);
	function pick(color) {
		peer.color = color || peer.automatic;
		root.style.setProperty('--peer-' + peer.index, peer.color);
		invoke?.({ action: 'color', index: peer.index, color });
	}
	custom.onchange = () => { pick(custom.value); drawEditor(); };
	for (const color of palette) {
		const swatch = button(swatches, color === peer.color ? '✓' : '', () => {
			pick(color);
			drawEditor();
			colorEditor.querySelector('button[aria-pressed="true"]')?.focus();
		}, color);
		swatch.style.background = color;
		swatch.setAttribute('aria-pressed', color === peer.color);
	}
	const actions = add(colorEditor, 'div', null, 'controls');
	button(actions, selected === editing ? labels.showAll : labels.isolate, () => {
		hiddenPeers.delete(editing.index);
		selected = selected === editing ? null : editing;
		draw();
	});
	const hide = button(actions, hiddenPeers.has(peer.index) ? labels.showSeries : labels.hideSeries, () => {
		if (!hiddenPeers.delete(peer.index)) hiddenPeers.add(peer.index);
		selected = null;
		draw();
	});
	hide.disabled = !hiddenPeers.has(peer.index) && ranked.filter(p => !hiddenPeers.has(p.index)).length <= 1;
	if (invoke && account) button(actions, labels.chat, () => invoke({ action: 'chat', index: peer.index }));
	button(actions, labels.resetColor, () => { pick(''); drawEditor(); });
}
let unit, start, finish, end, ranked, selected, available;
function preset() {
	dates.hidden = range.value !== 'custom';
	if (range.value === 'custom') return;
	const y = year - (range.value === 'last' ? 1 : 0);
	const rolling = range.value === 'rolling';
	const all = range.value === 'range';
	from.value = all ? iso(first) : iso(Date.UTC(y, rolling ? today.getMonth() - 11 : 0) / dayMs);
	to.value = all ? iso(last) : iso(Date.UTC(y, rolling ? today.getMonth() + 1 : 12, 0) / dayMs);
	reset();
}
function reset() {
	unit = period.value;
	const low = day(from.value), high = day(to.value);
	const valid = low <= high && low >= 0 && high <= day('9999-12-31');
	start = valid ? bucket(low, unit) : 0;
	end = finish = valid ? bucket(high, unit) : 0;
	selected = null;
	editing = null;
	hiddenPeers.clear();
	ranked = [];
	for (const peer of series) {
		const bins = new Map();
		let sum = 0;
		for (const [n, total, sent] of peer.days) {
			if (!valid || n < low || n > high) continue;
			const value = direction.value === 'sent' ? sent : direction.value === 'both' ? total : total - sent;
			const key = bucket(n, unit);
			bins.set(key, (bins.get(key) || 0) + value);
			sum += value;
		}
		if (sum) ranked.push({ ...peer, bins, sum });
	}
	ranked.sort((a, b) => b.sum - a.sum);
	available = ranked.slice();
	const rest = ranked.splice(Number(top.value));
	if (rest.length) {
		const bins = new Map();
		let sum = 0;
		for (const peer of rest) {
			sum += peer.sum;
			for (const [n, value] of peer.bins) bins.set(n, (bins.get(n) || 0) + value);
		}
		ranked.push({ name: labels.other, color: 'var(--muted)', sum, bins });
	}
	draw();
}
function draw() {
	plot.replaceChildren();
	legend.replaceChildren();
	detail.replaceChildren();
	const relative = display.value === '%';
	const visible = selected ? [selected] : ranked.filter(p => !hiddenPeers.has(p.index));
	person([null, ...available], selected?.index != null ? selected : null);
	const begin = Math.max(start, advance(end, unit, -11));
	back.disabled = begin <= start;
	forward.disabled = end >= finish;
	caption.textContent = '';
	if (!ranked.length) {
		drawEditor();
		detail.textContent = labels.empty;
		return;
	}
	const bars = [];
	let peak = 1;
	for (let n = begin; n <= end; n = advance(n, unit, 1)) {
		const values = visible.map(peer => peer.bins.get(n) || 0);
		const sum = values.reduce((a, b) => a + b, 0);
		peak = Math.max(peak, sum);
		bars.push({ n, sum, values });
	}
	caption.textContent = date(Math.max(day(from.value), begin)) + ' – ' + date(Math.min(day(to.value), advance(end, unit, 1) - 1));
	for (const { n, sum, values } of bars) {
		const col = add(plot, 'div', null, 'column');
		const left = Math.max(day(from.value), n);
		const right = Math.min(day(to.value), advance(n, unit, 1) - 1);
		const title = date(left) + (left === right ? '' : ' – ' + date(right)) + ' · ' + number(sum);
		const bar = button(col, '', () => {
			if (unit === 'daily') { show(); return; }
			openTab('messages');
			from.value = iso(Math.max(day(from.value), n));
			to.value = iso(Math.min(day(to.value), advance(n, unit, 1) - 1));
			range.value = 'custom';
			dates.hidden = false;
			period.value = unit === 'yearly' ? 'monthly' : 'daily';
			reset();
		}, title);
		bar.title = title;
		const show = () => {
			detail.replaceChildren();
			add(detail, 'b', title);
			values.forEach((v, i) => {
				if (!v) return;
				const line = add(detail, 'span');
				identity(line, visible[i]);
				line.append(' ' + number(v) + ' · ' + Math.round(100 * v / sum) + '%');
			});
		};
		bar.onmouseenter = bar.onfocus = show;
		values.forEach((v, i) => {
			if (!v) return;
			const slice = add(bar, 'i');
			slice.style.height = 100 * v / (relative ? sum : peak) + '%';
			paint(slice, visible[i]);
			bar.setAttribute('aria-label', bar.getAttribute('aria-label') + ', ' + visible[i].name + ' · ' + number(v));
		});
		add(col, 'span', date(n, unit === 'yearly' ? { year: 'numeric' } :
			unit === 'monthly' ? { month: 'short' } : { day: 'numeric', month: 'numeric' }));
		if (sum) show();
	}
	const chips = selected && !ranked.includes(selected) ? [selected, ...ranked] : ranked;
	for (const peer of chips) {
		const chip = button(legend, '', () => {
			if (peer.index == null) {
				selected = selected === peer ? null : peer;
			} else {
				editing = editing === peer ? null : peer;
			}
			draw();
			legend.querySelector('[data-index="' + peer.index + '"]')?.focus();
		}, peer.name + (peer.index == null ? '' : ' · ' + labels.chartColor));
		chip.dataset.index = peer.index;
		chip.setAttribute('aria-pressed', editing === peer || selected === peer);
		chip.classList.toggle('muted-peer', hiddenPeers.has(peer.index));
		identity(chip, peer, number(peer.sum));
	}
	drawEditor();
}
reset();

const stickerPane = sections.stickers;
const stickerImages = new Map();
function readStickerImages(container) {
	for (const tile of container.querySelectorAll('[data-sticker]')) {
		const image = tile.querySelector('img');
		if (image) stickerImages.set(tile.dataset.sticker, image.src);
	}
}
readStickerImages(stickerPane);
const hasPeople = account && stickerSeries.some(s => s.people?.length);
const stickerModes = ['podium', 'timeline'];
if (hasPeople) stickerModes.push('byPerson');
if (account || direct) stickerModes.push('insideJokes');
stickerPane.replaceChildren();
const stickerControls = add(stickerPane, 'div', null, 'controls');
const stickerMode = segments(stickerControls, labels.stickers, stickerModes, 'podium', drawStickers);
const stickerSummary = add(stickerControls, 'small');
const stickerPanel = add(stickerPane, 'section', null, 'sticker-panel');
const stickerHeader = add(stickerPanel, 'div', null, 'row');
const stickerTitle = add(stickerHeader, 'h2');
const stickerDirection = segments(stickerHeader, labels.direction, ['sent', 'received'],
	report.stickerTotals[0] ? 'sent' : 'received', drawStickers);
const peopleDirection = segments(stickerHeader, labels.direction, ['toPeople', 'fromPeople'], 'toPeople', () => {
	stickerDirection.value = peopleDirection.value === 'toPeople' ? 'sent' : 'received';
	drawStickers();
});
const stickerBody = add(stickerPanel, 'div');
const requestedStickers = new Set();
function requestArt(ids) {
	const pending = [...new Set(ids)].filter(id => !stickerImages.has(id) && !requestedStickers.has(id));
	if (!invoke || !pending.length) return;
	for (const id of pending) requestedStickers.add(id);
	invoke({ action: 'stickers', ids: pending });
}
let chosenSticker = '';
let chosenExchange = 0;
const stickerCount = (total, sent) => stickerDirection.value === 'sent' ? sent : total - sent;

function stickerImage(parent, id, emoji) {
	const art = add(parent, 'span', null, 'sticker-art');
	art.dataset.art = id;
	if (stickerImages.has(id)) {
		const img = add(art, 'img');
		img.src = stickerImages.get(id);
		img.alt = emoji;
	} else {
		art.textContent = emoji || '◇';
	}
}

function showPeople(sticker) {
	chosenSticker = sticker.id;
	stickerMode.value = 'byPerson';
	drawStickers();
	stickerBody.querySelector('[aria-pressed=true]')?.focus();
}
function drawStickerPeople(ranked, percent) {
	const sent = stickerDirection.value === 'sent';
	const active = stickerSeries.find(s => s.id === chosenSticker) || ranked[0] || stickerSeries[0];
	chosenSticker = active.id;
	stickerTitle.textContent = labels.leaderboard;
	const strip = add(stickerBody, 'div', null, 'pick-strip');
	const choices = ranked.includes(active) ? ranked : [active, ...ranked.slice(0, 9)];
	requestArt(choices.map(s => s.id));
	for (const sticker of choices) {
		const count = stickerCount(sticker.total, sticker.sent);
		const tile = button(strip, '', () => showPeople(sticker),
			(sticker.emoji || labels.stickers) + ' · ' + number(count));
		tile.setAttribute('aria-pressed', active === sticker);
		stickerImage(tile, sticker.id, sticker.emoji);
	}
	const rows = active.people.map(([index, to, from]) => ({
		peer: series[index],
		count: sent ? to : from,
		other: sent ? from : to,
	})).filter(row => row.count).sort((a, b) => b.count - a.count);
	const sum = stickerCount(active.total, active.sent);
	const hero = add(stickerBody, 'div', null, 'sticker-hero');
	stickerImage(hero, active.id, active.emoji);
	const copy = add(hero, 'div');
	add(copy, 'strong', labels[stickerDirection.value] + ' · ' + number(sum));
	add(copy, 'div', labels.people + ' · ' + number(rows.length));
	button(hero, labels.timeline + ' ›', () => {
		if (!sum) stickerDirection.value = sent ? 'received' : 'sent';
		stickerMode.value = 'timeline';
		drawStickers();
		stickerBody.querySelector('select')?.focus();
	});
	if (!sum) {
		add(stickerBody, 'p', labels.empty);
		return;
	}
	const head = add(stickerBody, 'div', null, 'rank-head');
	add(head, 'h2', sent ? labels.recipients : labels.sendersSticker);
	add(head, 'small', sent ? labels.sentShare : labels.receivedShare);
	const ranking = add(stickerBody, 'div', null, 'sticker-ranking');
	const shared = new Map(exchanges.map((entry, i) => [entry.index, i]));
	for (const [i, { peer, count, other }] of rows.entries()) {
		const item = shared.has(peer.index) ? button(ranking, '', () => {
			chosenExchange = shared.get(peer.index);
			stickerMode.value = 'insideJokes';
			drawStickers();
			stickerBody.querySelector('.peer-trigger')?.focus();
		}) : add(ranking, 'div');
		item.style.setProperty('--ink', 'var(--peer-' + peer.index + ')');
		add(item, 'span', number(i + 1), 'place');
		const text = identity(item, peer).lastChild;
		const track = add(text, 'span', null, 'track');
		add(track, 'i').style.width = 100 * count / sum + '%';
		add(text, 'small', (sent ? labels.received : labels.sent) + ' · ' + number(other));
		const metric = add(item, 'span', null, 'share');
		add(metric, 'b', number(count));
		add(metric, 'small', percent(count, sum));
		add(item, 'span', shared.has(peer.index) ? '›' : '', 'go');
		if (shared.has(peer.index)) item.title = labels.insideJokes;
	}
}
function drawStickers() {
	stickerBody.replaceChildren();
	const mode = stickerMode.value;
	stickerDirection.hidden = mode === 'insideJokes' || mode === 'byPerson';
	peopleDirection.hidden = mode !== 'byPerson';
	peopleDirection.value = stickerDirection.value === 'sent' ? 'toPeople' : 'fromPeople';
	const stickerRank = stickerSeries.filter(s => stickerCount(s.total, s.sent) > 0)
		.sort((a, b) => stickerCount(b.total, b.sent) - stickerCount(a.total, a.sent)).slice(0, 10);
	const total = report.stickerTotals[stickerDirection.value === 'sent' ? 0 : 1];
	const all = report.stickerTotals[0] + report.stickerTotals[1];
	const percent = (n, d) => (n / d || 0).toLocaleString(undefined, { style: 'percent', maximumFractionDigits: 1 });
	stickerSummary.textContent = number(all) + ' ' + labels.stickers + ' · ' + percent(all, sentTotal + recvTotal) + ' ' + labels.messages;
	stickerTitle.textContent = mode === 'podium' && stickerRank.length
		? labels.top + ' ' + stickerRank.length + ' · ' + labels.stickers : labels[mode];
	if (mode === 'byPerson') {
		drawStickerPeople(stickerRank, percent);
		return;
	}
	if (mode === 'insideJokes') {
		const shared = exchanges;
		if (!shared.length || !shared[chosenExchange]?.favorites.length) {
			add(stickerBody, 'p', labels.noShared);
			return;
		}
		const exchange = shared[chosenExchange];
		const peer = series[exchange.index];
		const intro = add(stickerBody, 'div', null, 'sticker-note');
		if (account) {
			const picker = peerPicker(intro, labels.sharedWith, i => {
				chosenExchange = i;
				drawStickers();
				stickerBody.querySelector('.peer-trigger').focus();
			});
			picker(shared.map(entry => series[entry.index]), peer);
			add(intro, 'span', labels.uniqueStickers + ' · ' + number(exchange.unique));
		} else {
			identity(intro, peer);
		}
		const favorites = exchange.favorites;
		requestArt(favorites.map(row => row[0]));
		const max = Math.max(...favorites.flatMap(([, , sent, received]) => [sent, received]));
		const list = add(stickerBody, 'div', null, 'sticker-exchanges');
		list.style.setProperty('--other', 'var(--peer-' + peer.index + ')');
		add(list, 'b', labels.sent);
		add(list, 'span');
		add(list, 'b', labels.received);
		for (const [id, emoji, sent, received] of favorites) {
			for (const [i, count] of [sent, received].entries()) {
				if (i) stickerImage(list, id, emoji);
				const meter = add(list, 'div');
				add(meter, 'span', number(count));
				const bar = add(meter, 'i');
				bar.style.width = 100 * count / max + '%';
			}
		}
		return;
	}

	if (!stickerRank.length) {
		add(stickerBody, 'p', labels.empty);
		return;
	}
	if (mode === 'podium') {
		const podium = add(stickerBody, 'div', null, 'podium');
		const grid = add(stickerBody, 'div', null, 'runners');
		const note = add(stickerBody, 'div', null, 'sticker-note');
		note.setAttribute('aria-live', 'polite');
		const tiles = stickerRank.map((sticker, rank) => {
			const tile = button(rank < 3 ? podium : grid, '', () => selectTile(rank));
			stickerImage(tile, sticker.id, sticker.emoji);
			const base = add(tile, 'span', null, 'plinth');
			add(base, 'span', rank < 3 ? rank + 1 : '#' + (rank + 1));
			const count = stickerCount(sticker.total, sticker.sent);
			add(base, 'b', number(count));
			if (rank < 3) add(base, 'small', percent(count, total));
			return tile;
		});
		function selectTile(rank) {
			const sticker = stickerRank[rank];
			chosenSticker = sticker.id;
			tiles.forEach((tile, i) => tile.setAttribute('aria-pressed', i === rank));
			note.replaceChildren();
			stickerImage(note, sticker.id, sticker.emoji);
			const text = add(note, 'div');
			const count = stickerCount(sticker.total, sticker.sent);
			add(text, 'strong', '#' + (rank + 1) + ' · ' + labels[stickerDirection.value] + ' ' + number(count));
			add(text, 'small', percent(count, total) + ' · ' + number(count) + ' / ' + number(total) + ' ' + labels.stickers);
			if (hasPeople) button(note, labels.byPerson + ' ›', () => showPeople(sticker));
			button(note, labels.timeline + ' ›', () => {
				stickerMode.value = 'timeline';
				drawStickers();
				stickerBody.querySelector('select').focus();
			});
		}
		selectTile(Math.max(0, stickerRank.findIndex(s => s.id === chosenSticker)));
		return;
	}
	if (!stickerHistoryComplete) add(stickerBody, 'p', labels.historyLimited);
	const timelineChoices = [...stickerRank, ...stickerSeries.filter(s =>
		!stickerRank.includes(s) && stickerCount(s.total, s.sent) > 0)];
	const active = timelineChoices.find(s => s.id === chosenSticker) || stickerRank[0];
	const choices = timelineChoices.map(s => s.id);
	requestArt(choices);
	const note = add(stickerBody, 'div', null, 'sticker-note');
	stickerImage(note, active.id, active.emoji);
	add(note, 'strong', labels[stickerDirection.value] + ' · ' + number(stickerCount(active.total, active.sent)));
	const choice = select(note, labels.chooseSticker, choices, active.id, value => {
		chosenSticker = value;
		drawStickers();
		stickerBody.querySelector('select')?.focus();
	});
	timelineChoices.forEach((s, i) => {
		choice.options[i].textContent = (s.emoji || '◇') + ' · ' + number(stickerCount(s.total, s.sent));
	});

	if (hasPeople) button(note, labels.byPerson + ' ›', () => showPeople(active));
	const months = [...new Set(timelineChoices.flatMap(s => s.months.map(row => row[0])))].sort();
	if (!months.length) return;
	const byMonth = new Map(active.months.map(([month, total, sent]) => [month, stickerCount(total, sent)]));
	const monthList = add(stickerBody, 'div', null, 'month-chart');
	const max = Math.max(1, ...byMonth.values());
	for (const month of months) {
		const count = byMonth.get(month) || 0;
		const column = add(monthList, 'div');
		add(column, 'small', number(count));
		const bar = add(column, 'i');
		bar.style.height = 100 * count / max + '%';
		add(column, 'small', date(day(month), { month: 'short', year: '2-digit' }));
	}
	add(stickerBody, 'h2', labels.monthlyFavorites);
	const strip = add(stickerBody, 'div', null, 'runners favorites');
	const byId = new Map(timelineChoices.map(s => [s.id, s]));
	for (const [month, id, count] of stickerMonthly[stickerDirection.value === 'sent' ? 0 : 1]) {
		const s = byId.get(id);
		if (!s) continue;
		const tile = button(strip, '', () => {
			chosenSticker = s.id;
			drawStickers();
			stickerBody.querySelector('select')?.focus();
		});
		tile.setAttribute('aria-pressed', active.id === s.id);
		add(tile, 'small', date(day(month), { month: 'short', year: 'numeric' }));
		stickerImage(tile, s.id, s.emoji);
		add(tile, 'b', number(count));
	}
}
window.updateStickerImages = html => {
	const template = document.createElement('template');
	template.innerHTML = html;
	readStickerImages(template.content);
	for (const art of stickerBody.querySelectorAll('[data-art]')) {
		const src = stickerImages.get(art.dataset.art);
		if (!src || art.querySelector('img')) continue;
		const emoji = art.textContent;
		art.replaceChildren();
		const img = add(art, 'img');
		img.alt = emoji;
		img.src = src;
	}
};
drawStickers();

const calendar = document.createElement('div');
activity.prepend(calendar);
const head = add(calendar, 'div', null, 'controls');
add(head, 'h2', labels.calendar);
const years = [...new Set([...daily.keys()].map(n => iso(n).slice(0, 4)))].sort().reverse();
const current = select(head, labels.calendar, years, years[0], drawCalendar);
const grid = add(calendar, 'div', null, 'calendar');
const readout = add(calendar, 'div', null, 'detail');
function drawCalendar() {
	grid.replaceChildren();
	const a = Date.UTC(Number(current.value), 0) / dayMs;
	const b = Date.UTC(Number(current.value) + 1, 0) / dayMs;
	let max = 1;
	for (let n = a; n < b; ++n) max = Math.max(max, daily.get(n)?.[0] || 0);
	for (let n = a; n < b; ++n) {
		const [total, sent] = daily.get(n) || [0, 0];
		const text = date(n) + ' · ' + labels.sent + ' ' + number(sent) + ' · ' + labels.received + ' ' + number(total - sent);
		const cell = button(grid, '', () => { readout.textContent = text; }, text);
		cell.title = text;
		cell.onmouseenter = cell.onfocus = cell.onclick;
		if (n === a) cell.style.gridRowStart = 1 + (n + 3) % 7;
		if (total) {
			cell.style.background = 'var(--accent)';
			cell.style.opacity = .22 + .78 * Math.sqrt(total / max);
			cell.onclick();
		}
	}
}
drawCalendar();
add(activity, 'h2', labels.hours);
const histogram = add(activity, 'div', null, 'plot hours');
const hourLabel = h => String(h).padStart(2, '0') + ':00';
const peak = Math.max(...hours);
hours.forEach((value, hour) => {
	const col = add(histogram, 'div', null, 'column');
	const bar = add(col, 'div');
	bar.title = hourLabel(hour) + ' · ' + number(value);
	const fill = add(bar, 'i');
	fill.style.height = 100 * value / peak + '%';
	if (!(hour % 3)) add(col, 'span', hourLabel(hour));
});
add(records, 'h2', labels.records);
row(records, labels.streak, streak(false));
row(records, labels.mutual, streak(true));
row(records, labels.rate, number(Math.round(hours.reduce((a,b) => a+b, 0) / daily.size)));
row(records, labels.peak, hourLabel(hours.indexOf(peak)) + ' · ' + number(peak));
if (!account) {
	add(records, 'h2', labels.balance);
	for (const p of series.filter(p => p.days.length).sort((a,b) => b.starts - a.starts).slice(0, 10)) row(records, p, number(p.starts));
	add(records, 'h2', labels.responses);
	for (const p of series.filter(p => p.median !== '—').sort((a,b) => b.days.length - a.days.length).slice(0, 10)) {
		row(records, p, p.median);
	}
}
for (const table of [summary, overview.querySelector('table')]) table.classList.add('summary');
root.classList.add('dashboard');
invoke?.({ action: 'ready' });
})();
