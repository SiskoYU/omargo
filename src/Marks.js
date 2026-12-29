.pragma library

// Where the labels of the marks go, and from which side an arrow points. Every
// box here is {x, y, width, height} on the overlay's own monitor. An area is the
// {width, height} of that monitor, and the top of it that is taken by a strip.

const gap = 8;
const reach = 56;

function overlap(a, b) {
    const w = Math.min(a.x + a.width, b.x + b.width) - Math.max(a.x, b.x);
    const h = Math.min(a.y + a.height, b.y + b.height) - Math.max(a.y, b.y);
    return w > 0 && h > 0 ? w * h : 0;
}

function kept(box, area) {
    return {
        x: Math.round(Math.max(gap, Math.min(area.width - box.width - gap, box.x))),
        y: Math.round(Math.max(area.top + gap, Math.min(area.height - box.height - gap, box.y))),
        width: box.width, height: box.height
    };
}

// What the mark itself covers, a little wider than the thing it marks.
function outline(mark) {
    const room = mark.shape === "circle" ? 10 : mark.shape === "box" ? 5 : 0;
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
