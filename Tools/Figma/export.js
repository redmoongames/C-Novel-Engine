function slug(value) {
  return value.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');
}

function uniqueId(name, sourceId, used) {
  let base = slug(name);
  if (!/^[a-z]/.test(base)) base = `node-${base || slug(sourceId)}`;
  base = base.slice(0, 54);
  let id = base;
  for (let suffix = 2; used.has(id); ++suffix) id = `${base}-${suffix}`;
  used.add(id);
  return id;
}

function solidColor(paint) {
  const { r, g, b } = paint.color;
  return '#' + [r, g, b, paint.opacity ?? 1].map(value =>
    Math.round(255 * value).toString(16).padStart(2, '0')).join('');
}

const alignments = { MIN: 'flex-start', CENTER: 'center', MAX: 'flex-end', SPACE_BETWEEN: 'space-between' };

async function exportFrame(frame, components) {
  const ids = new Set();
  const images = {};
  const issues = [];

  async function visit(layer, parent, depth) {
    if (depth > 48 || ids.size >= 512) throw new Error('The frame exceeds 512 layers or 48 nesting levels.');
    const split = layer.name.match(/\s*@9slice\((\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\)\s*$/i);
    const raster = /\s*@raster\s*$/i.test(layer.name);
    if (/@9slice\b/i.test(layer.name) && !split) throw new Error(`Use @9slice(top,right,bottom,left) on ${layer.name}.`);
    const name = split ? layer.name.slice(0, split.index).trim() : layer.name.replace(/\s*@raster\s*$/i, '');
    const id = uniqueId(name, layer.id, ids);
    const warn = message => issues.push({ node: id, message });
    const node = { id, name, sourceId: layer.id, kind: 'panel', style: {} };
    const component = layer.type === 'INSTANCE' ? await layer.getMainComponentAsync() : null;
    const componentName = component?.name ?? layer.name;
    const mappedRole = Object.hasOwn(components, componentName) ? components[componentName] : undefined;
    if (!parent && (raster || split || mappedRole === 'button')) throw new Error('Use an unmarked frame as the root.');

    for (const [axis, mode] of [['width', layer.layoutSizingHorizontal], ['height', layer.layoutSizingVertical]]) {
      node[axis] = Math.max(1, layer[axis] ?? 1);
      node[`${axis}Mode`] = mode ? mode.toLowerCase() : 'fixed';
    }
    const paints = Array.isArray(layer.fills) ? layer.fills.filter(paint => paint.visible !== false) : [];
    const paintedImage = paints.some(paint => paint.type === 'IMAGE');
    const hasChildren = layer.children?.some(child => child.visible !== false);
    const isDecoration = raster || (paintedImage && !hasChildren && parent) || layer.type === 'VECTOR' || layer.type === 'BOOLEAN_OPERATION';
    if (split || (isDecoration && mappedRole !== 'button')) {
      if (layer.width > 4096 || layer.height > 4096) throw new Error(`The image ${name} exceeds 4096 × 4096.`);
      if (split && hasChildren) {
        throw new Error(`Mark the separate background layer of ${name} for 9-slice. Keep text and controls outside it.`);
      }
      images[id] = figma.base64Encode(await layer.exportAsync({ format: 'PNG', constraint: { type: 'SCALE', value: 1 } }));
      node.image = id;
      if (split) node.slices = split.slice(1).map(Number);
      node.kind = 'image';
      if (parent && layer.layoutPositioning === 'ABSOLUTE') node.position = { left: layer.x, top: layer.y };
      return node;
    }

    if (paints.length === 1 && paints[0].type === 'SOLID')
      node.style[layer.type === 'TEXT' ? 'color' : 'background-color'] = solidColor(paints[0]);
    else if (paints.length > 0) warn('Multiple or non-solid fills need an RCSS rule or a separate @raster layer.');
    if (layer.effects?.some(effect => effect.visible !== false)) warn('Add the effect in Studio or export the decoration with @raster.');
    if (layer.isMask) warn('Masks need to be recreated in Studio or exported as part of a decorative layer.');
    if (layer.rotation && Math.abs(layer.rotation) > 0.01) warn('Rotation needs to be adjusted in Studio.');
    if (layer.layoutPositioning === 'ABSOLUTE') warn('An absolutely positioned layer was placed in the flow. Adjust its placement in Studio.');
    if (typeof layer.cornerRadius === 'number' && layer.cornerRadius > 0) node.style['border-radius'] = layer.cornerRadius;

    if (mappedRole === 'button') {
      node.kind = 'button';
      const label = layer.children?.find(child => child.type === 'TEXT' && child.visible !== false);
      node.text = label?.characters ?? name;
      if (label && Array.isArray(label.fills) && label.fills[0]?.type === 'SOLID') node.style.color = solidColor(label.fills[0]);
      if (label && typeof label.fontSize === 'number') node.style['font-size'] = label.fontSize;
      if (layer.children?.some(child => child !== label && child.visible !== false)) warn('The button label was retained. Reattach additional decoration in Studio.');
      return node;
    }
    if (layer.type === 'TEXT') {
      node.kind = 'label';
      node.text = layer.characters;
      if (typeof layer.fontSize === 'number') node.style['font-size'] = layer.fontSize;
      if (layer.fontName !== figma.mixed && layer.fontName?.family) node.style.fontFamily = layer.fontName.family;
      if (['LEFT', 'CENTER', 'RIGHT'].includes(layer.textAlignHorizontal))
        node.style.textAlign = layer.textAlignHorizontal.toLowerCase();
      if (layer.fontName === figma.mixed) warn('Mixed text runs use the project default font.');
      return node;
    }
    if (!layer.children) {
      warn(`The ${layer.type} layer became an editable panel.`);
      return node;
    }
    node.layout = layer.layoutMode === 'HORIZONTAL' ? 'row' : 'column';
    if (layer.layoutMode === 'HORIZONTAL' || layer.layoutMode === 'VERTICAL') {
      node.gap = Math.max(0, layer.itemSpacing);
      node.align = alignments[layer.counterAxisAlignItems];
      node.justify = alignments[layer.primaryAxisAlignItems];
      node.style.padding = [layer.paddingTop, layer.paddingRight, layer.paddingBottom, layer.paddingLeft]
        .map(value => Math.max(0, Math.round(value)));
      if (layer.itemSpacing < 0 || layer.layoutWrap === 'WRAP') warn('Overlapping or wrapping Auto Layout needs adjustment in Studio.');
    } else if (layer.children.length) warn('Children were placed in a column. Use Auto Layout to preserve their flow.');
    node.children = [];
    for (const child of layer.children) {
      if (child.visible === false) continue;
      const imported = await visit(child, layer, depth + 1);
      if (imported.slices && child.layoutPositioning === 'ABSOLUTE' && !node.image) {
        node.image = imported.image;
        node.slices = imported.slices;
      } else node.children.push(imported);
    }
    return node;
  }

  const root = await visit(frame, null, 0);
  return { format: 'cnovel-ui', version: 1, title: frame.name, source: {
    kind: 'figma', page: figma.currentPage.id, node: frame.id
  }, root, images, issues };
}

figma.showUI(__html__, { width: 380, height: 300, themeColors: true });
figma.ui.onmessage = async ({ components }) => {
  try {
    const selection = figma.currentPage.selection;
    if (selection.length !== 1 || selection[0].type !== 'FRAME') throw new Error('Select one frame.');
    if (typeof components !== 'object' || !components || Array.isArray(components) ||
        Object.values(components).some(role => role !== 'button' && role !== 'panel'))
      throw new Error('Map component names to "button" or "panel".');
    const data = await exportFrame(selection[0], components);
    figma.ui.postMessage({ data, filename: `${slug(data.title) || 'screen'}.cnui.json` });
  } catch (error) {
    figma.ui.postMessage({ error: error.message });
  }
};
