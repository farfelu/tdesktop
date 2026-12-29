(() => {
'use strict';

const { labels, theme, series, hours, account } = JSON.parse(document.getElementById('data').textContent);
const root = document.documentElement;
for (const [key, value] of Object.entries(theme)) {
	root.style.setProperty('--' + key, value);
}
root.style.colorScheme = theme.dark ? 'dark' : 'light';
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
window.updateProfileColors = colors => {
	for (const [index, color] of Object.entries(colors)) {
		root.style.setProperty('--photo-' + index, color);
	}
};

for (const [index, peer] of series.entries()) {
	peer.index = index;
	for (const row of peer.days) {
		const n = row[0] = day(row[0]);
		const counts = daily.get(n) || [0, 0];
		counts[0] += row[1];
		counts[1] += row[2];
		daily.set(n, counts);
	}
}
if (!daily.size) return;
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
	add(line, 'span', name);
	add(line, 'b', value);
}
function paint(el, peer) {
	el.style.backgroundColor = peer.index == null
		? peer.color
		: 'var(--photo-' + peer.index + ', ' + peer.color + ')';
}
function dot(parent, peer) {
	paint(add(parent, 'i'), peer);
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

const nav = document.createElement('nav');
main.querySelector('h1').after(nav);
const overview = document.createElement('div');
main.querySelector('table').after(overview);
const activity = document.getElementById('activity');
const records = add(main, 'div');
const sections = { overview, activity, people: document.getElementById('people'),
	media: document.getElementById('media'), stickers: document.getElementById('stickers'), records };
function openTab(key) {
	for (const [name, el] of Object.entries(sections)) {
		el.hidden = name !== key;
	}
	main.querySelector('table').hidden = key !== 'overview';
	for (const tab of nav.children) tab.setAttribute('aria-pressed', tab.dataset.key === key);
}
for (const key of Object.keys(sections)) {
	button(nav, labels[key], () => openTab(key)).dataset.key = key;
}
main.insertBefore(records, sections.stickers.nextSibling);
openTab('overview');

add(overview, 'h2', account ? labels.byChat : labels.bySender);
const filters = add(overview, 'div', null, 'controls');
const types = ['all', 'contacts', 'groups', 'bots', 'saved'];
const hasSent = series.some(p => p.days.some(d => d[2]));
const initial = account && series.some(p => p.type === 'contacts' && p.days.some(d => d[2])) ? 'contacts' : 'all';
const kind = select(filters, labels.type, types, initial, reset);
kind.hidden = !account;
const direction = select(filters, labels.direction, ['sent', 'received', 'both'], account && hasSent ? 'sent' : 'both', reset);
const range = select(filters, labels.range, ['range', 'year', 'last', 'rolling', 'custom'], 'range', preset);
const dates = add(overview, 'div', null, 'controls');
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
const options = add(overview, 'div', null, 'controls');
const period = select(options, labels.period, periods, 'monthly', reset);
const top = select(options, labels.top, ['5', '10', '20'], '5', reset);
for (const opt of top.options) opt.textContent = labels.top + ' ' + opt.value;
const person = add(options, 'select', null, 'person');
person.setAttribute('aria-label', account ? labels.chat : labels.people);
person.onchange = () => {
	selected = person.value === '' ? null : available[Number(person.value)];
	draw();
};
const percent = button(options, '%', () => {
	percent.setAttribute('aria-pressed', percent.getAttribute('aria-pressed') !== 'true');
	draw();
}, labels.distribution);
const pager = add(options, 'div', null, 'pager');
const back = button(pager, '‹', () => { end = Math.max(start, advance(end, unit, -12)); draw(); }, labels.previous);
const caption = add(pager, 'span');
const forward = button(pager, '›', () => { end = Math.min(finish, advance(end, unit, 12)); draw(); }, labels.next);
const plot = add(overview, 'div', null, 'plot');
const detail = add(overview, 'div', null, 'detail');
const legend = add(overview, 'div', null, 'legend');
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
	ranked = [];
	for (const peer of series) {
		if (kind.value !== 'all' && kind.value !== peer.type) continue;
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
	person.replaceChildren(new Option(account ? labels.chat : labels.people, ''));
	for (const [i, p] of available.entries()) {
		person.add(new Option(p.name, i));
	}
	person.disabled = !available.length;
	const rest = ranked.splice(Number(top.value));
	if (rest.length) {
		const bins = new Map();
		let sum = 0;
		for (const peer of rest) {
			sum += peer.sum;
			for (const [n, value] of peer.bins) bins.set(n, (bins.get(n) || 0) + value);
		}
		ranked.push({ name: labels.other, color: theme.muted, sum, bins });
	}
	draw();
}
function draw() {
	plot.replaceChildren();
	legend.replaceChildren();
	detail.replaceChildren();
	const relative = percent.getAttribute('aria-pressed') === 'true';
	const visible = selected ? [selected] : ranked;
	const choice = available.indexOf(selected);
	person.value = choice < 0 ? '' : String(choice);
	const begin = Math.max(start, advance(end, unit, -11));
	back.disabled = begin <= start;
	forward.disabled = end >= finish;
	caption.textContent = '';
	if (!ranked.length) {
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
				dot(line, visible[i]);
				line.append(visible[i].name + ' ' + number(v) + ' · ' + Math.round(100 * v / sum) + '%');
			});
		};
		bar.onmouseenter = bar.onfocus = show;
		values.forEach((v, i) => {
			if (!v) return;
			const slice = add(bar, 'i');
			slice.style.height = 100 * v / (relative ? sum : peak) + '%';
			paint(slice, visible[i]);
			bar.title += '\n' + visible[i].name + ' · ' + number(v);
		});
		add(col, 'span', date(n, unit === 'yearly' ? { year: 'numeric' } :
			unit === 'monthly' ? { month: 'short' } : { day: 'numeric', month: 'numeric' }));
		if (sum) show();
	}
	const chips = selected && !ranked.includes(selected) ? [selected, ...ranked] : ranked;
	if (window.external && typeof window.external.invoke === 'function') {
		const indices = chips.map(p => p.index).filter(i => i != null && !requested.has(i));
		if (indices.length) {
			indices.forEach(i => requested.add(i));
			window.external.invoke(JSON.stringify(indices));
		}
	}
	for (const peer of chips) {
		const chip = button(legend, '', () => { selected = selected === peer ? null : peer; draw(); });
		chip.setAttribute('aria-pressed', selected === peer);
		dot(chip, peer);
		chip.append(peer.name + ' · ' + number(peer.sum));
	}
}
reset();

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
			cell.style.background = theme.accent;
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
	for (const p of [...series].sort((a,b) => b.starts - a.starts).slice(0, 10)) row(records, p.name, number(p.starts));
	add(records, 'h2', labels.responses);
	for (const p of series.filter(p => p.median !== '—').sort((a,b) => b.days.length - a.days.length).slice(0, 10)) {
		row(records, p.name, p.median);
	}
}
main.querySelector('table').classList.add('summary');
root.classList.add('dashboard');
})();
