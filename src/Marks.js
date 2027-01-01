.pragma library

// Where the labels of the marks go, and from which side an arrow points. Every
// box here is {x, y, width, height} on the overlay's own monitor. An area is the
// {width, height} of that monitor, and the top of it that is taken by a strip; on the left
// it begins at 0 when it doesn't say.

const gap = 8;
const reach = 56;

function overlap(a, b) {
    const w = Math.min(a.x + a.width, b.x + b.width) - Math.max(a.x, b.x);
    const h = Math.min(a.y + a.height, b.y + b.height) - Math.max(a.y, b.y);
    return w > 0 && h > 0 ? w * h : 0;
}

function kept(box, area) {
    return {
        x: Math.round(Math.max((area.left || 0) + gap, Math.min(area.width - box.width - gap, box.x))),
        y: Math.round(Math.max(area.top + gap, Math.min(area.height - box.height - gap, box.y))),
        width: box.width, height: box.height
    };
}

// What the mark itself covers, a little wider than the thing it marks.
function outline(mark) {
    const room = mark.shape === "circle" ? 10 : mark.shape === "box" ? 5 : mark.shape === "highlight" ? 3 : mark.pen ? mark.pen.thick / 2 + 2 : 0;
    return { x: mark.x - room, y: mark.y - room, width: mark.width + 2 * room, height: mark.height + 2 * room };
}

// The places a label could go, the best first: under the thing, over it, and
// beside it; for an arrow, each at the far end of the arrow, the roomiest
// side first.
function places(mark, box, size, area) {
    const far = mark.shape === "arrow" ? reach : gap;
    const middle = { x: box.x + box.width / 2, y: box.y + box.height / 2 };
    const sides = {
        below: { x: middle.x - size.width / 2, y: box.y + box.height + far },
        above: { x: middle.x - size.width / 2, y: box.y - far - size.height },
        right: { x: box.x + box.width + far, y: middle.y - size.height / 2 },
        left: { x: box.x - far - size.width, y: middle.y - size.height / 2 }
    };
    const room = {
        below: area.height - box.y - box.height - size.height, above: box.y - area.top - size.height,
        right: area.width - box.x - box.width - size.width, left: box.x - size.width
    };
    const order = ["below", "above", "right", "left"];
    if (mark.shape === "arrow")
        order.sort((a, b) => room[b] - room[a]);
    if (mark.shape === "note")
        return [{ side: "", x: box.x, y: box.y }].concat(order.map(side => Object.assign({ side: side }, sides[side])));
    return order.map(side => Object.assign({ side: side }, sides[side]));
}

// For each mark {side, x, y} of its label. A label stays on the monitor and off
// the marks and the labels before it, as long as there is such a place.
function arrange(marks, sizes, area) {
    const outlines = marks.map(outline);
    const taken = outlines.filter((box, i) => marks[i].shape !== "note");
    return marks.map((mark, i) => {
        const size = sizes[i];
        let best = null, least = Infinity;
        for (const place of places(mark, outlines[i], size, area)) {
            const wanted = { x: place.x, y: place.y, width: size.width, height: size.height };
            const box = kept(wanted, area);
            const moved = Math.abs(box.x - wanted.x) + Math.abs(box.y - wanted.y);
            const cost = taken.reduce((sum, other) => sum + overlap(box, other), 0) + (mark.shape === "arrow" ? moved * 20 : 0);
            if (cost < least) {
                least = cost;
                best = Object.assign(box, { side: place.side });
            }
            if (cost === 0)
                break;
        }
        if (size.width > 0)
            taken.push(best);
        return best;
    });
}

// Where the list of labels goes: beside all that is marked, or in a corner, where it covers
// the least of it and is the nearest.
function aside(marks, size, area) {
    const right = area.width - size.width - 24, top = area.top + 24, bottom = area.height - size.height - 24;
    let best = { x: right, y: top }, least = Infinity;
    if (marks.length === 0)
        return best;
    const all = marks.map(outline);
    const from = { x: Math.min(...all.map(box => box.x)), y: Math.min(...all.map(box => box.y)) };
    const to = { x: Math.max(...all.map(box => box.x + box.width)), y: Math.max(...all.map(box => box.y + box.height)) };
    const middle = { x: (from.x + to.x) / 2, y: (from.y + to.y) / 2 };
    // A mark's number is outside of it, and needs its place too.
    const away = 64;
    const found = [{ x: to.x + away, y: middle.y - size.height / 2 }, { x: from.x - away - size.width, y: middle.y - size.height / 2 },
                   { x: middle.x - size.width / 2, y: to.y + away }, { x: middle.x - size.width / 2, y: from.y - away - size.height },
                   best, { x: 24, y: top }, { x: right, y: bottom }, { x: 24, y: bottom }];
    for (const one of found) {
        const box = { x: Math.max(24, Math.min(right, one.x)), y: Math.max(top, Math.min(bottom, one.y)), width: size.width, height: size.height };
        const cost = all.reduce((sum, other) => sum + overlap(box, other), 0) * 1000 + Math.hypot(box.x + size.width / 2 - middle.x, box.y + size.height / 2 - middle.y);
        if (cost < least) {
            least = cost;
            best = box;
        }
    }
    return { x: Math.round(best.x), y: Math.round(best.y) };
}

// What a pen draws through these points, as an SVG path: flowing from one to the next, or
// straight with corners.
function path(line, straight, closed) {
    const n = line.length, at = i => closed ? line[(i + n) % n] : line[Math.max(0, Math.min(n - 1, i))];
    const shown = number => Math.round(number * 10) / 10;
    let found = "M" + shown(line[0].x) + " " + shown(line[0].y);
    for (let i = 0; i < (closed ? n : n - 1); ++i) {
        const before = at(i - 1), from = at(i), to = at(i + 1), after = at(i + 2);
        if (straight || n < 3) {
            found += " L" + shown(to.x) + " " + shown(to.y);
            continue;
        }
        // No further than a part of the way to the next, or a sharp turn would make a loop.
        const way = Math.hypot(to.x - from.x, to.y - from.y);
        const lean = (a, b) => {
            const x = b.x - a.x, y = b.y - a.y, length = Math.hypot(x, y) || 1;
            return { x: x / length * Math.min(length / 6, way / 2.5), y: y / length * Math.min(length / 6, way / 2.5) };
        };
        const out = lean(before, to), into = lean(from, after);
        found += " C" + [from.x + out.x, from.y + out.y, to.x - into.x, to.y - into.y, to.x, to.y].map(shown).join(" ");
    }
    return found + (closed ? " Z" : "");
}

// The head of an arrow at the end of such a line, as a path of its own.
function head(line, thick) {
    const to = line[line.length - 1];
    // From some way back, for the last bit says little about where it goes.
    let from = line[0];
    for (let i = line.length - 2; i >= 0; --i)
        if (Math.hypot(to.x - line[i].x, to.y - line[i].y) > thick * 3) {
            from = line[i];
            break;
        }
    const angle = Math.atan2(to.y - from.y, to.x - from.x), wing = 9 + thick * 2.2;
    const back = turn => Math.round((to.x - wing * Math.cos(angle + turn)) * 10) / 10 + " " + Math.round((to.y - wing * Math.sin(angle + turn)) * 10) / 10;
    return "M" + back(0.5) + " L" + to.x + " " + to.y + " L" + back(-0.5);
}

// The arrow from its label to the thing: a slight curve, and its head. from
// and to are its ends, bend the point the curve leans to.
function arrow(label, box) {
    const horizontal = label.side === "left" || label.side === "right";
    const forward = label.side === "left" || label.side === "above" ? 1 : -1;
    const from = horizontal
        ? { x: forward > 0 ? label.x + label.width + 4 : label.x - 4, y: label.y + label.height / 2 }
        : { x: label.x + label.width / 2, y: forward > 0 ? label.y + label.height + 4 : label.y - 4 };
    const to = horizontal
        ? { x: forward > 0 ? box.x - 5 : box.x + box.width + 5, y: box.y + box.height / 2 }
        : { x: box.x + box.width / 2, y: forward > 0 ? box.y - 5 : box.y + box.height + 5 };
    const lean = 9;
    const bend = { x: (from.x + to.x) / 2 + (horizontal ? 0 : lean), y: (from.y + to.y) / 2 - (horizontal ? lean : 0) };
    const angle = Math.atan2(to.y - bend.y, to.x - bend.x), wing = 11;
    const back = turn => ({ x: to.x - wing * Math.cos(angle + turn), y: to.y - wing * Math.sin(angle + turn) });
    return { from: from, to: to, bend: bend, one: back(0.55), other: back(-0.55) };
}

// Makes a list hold these keys, in this order. What was in it already stays, and so does what
// is shown for it: nothing blinks or is made a second time.
function follow(list, wanted) {
    const all = new Set(wanted);
    for (let i = list.count - 1; i >= 0; --i)
        if (!all.has(list.get(i).key))
            list.remove(i);
    wanted.forEach((key, i) => {
        let at = i;
        while (at < list.count && list.get(at).key !== key)
            ++at;
        if (at === list.count)
            list.insert(i, { key: key });
        else if (at !== i)
            list.move(at, i, 1);
    });
}
