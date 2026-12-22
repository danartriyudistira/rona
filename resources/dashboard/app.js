(function () {
  'use strict';

  const $ = (id) => document.getElementById(id);
  const clone = (value) => JSON.parse(JSON.stringify(value));

  let serverState = {
    dashboard: null,
    catalog: { width: 1280, height: 720, columns: [], layers: [], targets: [] },
    midi: { devices: [], learning: false, learn_control: 0 },
    live: { values: {} }
  };
  let config = null;
  let selectedId = null;
  let selectedCellIndex = 0;
  let lastInspectorControlId = null;
  let dirty = false;
  let lastServerDashboardJson = '';
  let wasLearning = false;
  let learnControlId = 0;
  let learnCellIndex = 0;

  const canvasEl = $('canvas');
  const viewportEl = $('canvasViewport');

  const SERVER_PROTOCOL = 3;

  function checkProtocol(data) {
    const protocol = Number(data && data.protocol);
    if (!Number.isFinite(protocol) || protocol < SERVER_PROTOCOL) {
      setStatus('Editor lebih baru dari RONA yang berjalan — restart RONA agar grid Rotary/Fader tersimpan.', 'err');
      return false;
    }
    return true;
  }

  function setStatus(text, cls) {
    const el = $('status');
    el.textContent = text;
    el.className = 'status' + (cls ? ' ' + cls : '');
  }

  function markDirty() {
    dirty = true;
    setStatus('Modified — click Apply to RONA');
  }

  function activeLayout() {
    if (!config || !Array.isArray(config.layouts) || config.layouts.length === 0) return null;
    return config.layouts.find((l) => l.id === config.active_layout) || config.layouts[0];
  }

  function findControl(id) {
    if (!config) return null;
    for (const layout of config.layouts) {
      for (const control of layout.controls || []) {
        if (control.id === id) return control;
      }
    }
    return null;
  }

  function selectedControl() {
    return selectedId ? findControl(selectedId) : null;
  }

  function nextControlId() {
    let maxId = 0;
    for (const layout of config.layouts || []) {
      for (const control of layout.controls || []) {
        maxId = Math.max(maxId, Number(control.id) || 0);
      }
    }
    config.next_control_id = Math.max(Number(config.next_control_id) || 1, maxId + 1);
    return config.next_control_id++;
  }

  function nextLayoutId() {
    let maxId = 0;
    for (const layout of config.layouts || []) maxId = Math.max(maxId, Number(layout.id) || 0);
    config.next_layout_id = Math.max(Number(config.next_layout_id) || 1, maxId + 1);
    return config.next_layout_id++;
  }

  function defaultMidi() {
    return { enabled: false, device: '', channel: -1, message: 'cc', number: 0, invert: false };
  }

  function defaultPiano() {
    return { start_note: 48, octaves: 4, channel: -1, device: '' };
  }

  function emptyCell(value) {
    const v = Number(value);
    return {
      label: '',
      actions: [],
      value: Number.isFinite(v) ? Math.max(0, Math.min(1, v)) : 0,
      midi: defaultMidi(),
      bindings: []
    };
  }

  function normalizeBinding(binding) {
    if (!binding || typeof binding !== 'object') return binding;
    binding.target = binding.target || '';
    binding.min = Number(binding.min);
    if (!Number.isFinite(binding.min)) binding.min = 0;
    binding.max = Number(binding.max);
    if (!Number.isFinite(binding.max)) binding.max = 1;
    binding.curve = binding.curve || 'linear';
    return binding;
  }

  function normalizeClientConfig() {
    if (!config || typeof config !== 'object') config = {};
    if (!Array.isArray(config.layouts) || config.layouts.length === 0) {
      config.layouts = [{
        id: 1,
        name: 'Performance',
        width: 1600,
        height: 900,
        background: '#101214',
        grid: 16,
        snap: true,
        controls: []
      }];
    }
    let maxLayout = 0;
    let maxControl = 0;
    const usedControlIds = new Set();
    for (const layout of config.layouts) {
      layout.id = Number(layout.id) || 0;
      if (!layout.id) layout.id = ++maxLayout;
      maxLayout = Math.max(maxLayout, layout.id);
      layout.name = String(layout.name || 'Layout');
      layout.width = Math.max(320, Math.min(7680, Number(layout.width) || 1600));
      layout.height = Math.max(180, Math.min(4320, Number(layout.height) || 900));
      layout.background = layout.background || '#101214';
      layout.grid = Math.max(1, Math.min(256, Number(layout.grid) || 16));
      layout.snap = layout.snap !== false;
      if (!Array.isArray(layout.controls)) layout.controls = [];
      for (const control of layout.controls) {
        control.id = Number(control.id) || 0;
        if (!control.id || usedControlIds.has(control.id)) {
          control.id = maxControl + 1000;
          while (usedControlIds.has(control.id)) control.id += 1;
        }
        usedControlIds.add(control.id);
        maxControl = Math.max(maxControl, control.id);
        control.type = control.type || 'rotary';
        control.label = String(control.label || 'Control');
        control.color = control.color || '#80FFD2';
        control.x = Number(control.x) || 0;
        control.y = Number(control.y) || 0;
        control.width = Math.max(24, Number(control.width) || 140);
        control.height = Math.max(24, Number(control.height) || 140);
        control.value = Math.max(0, Math.min(1, Number(control.value) || 0));
        control.bipolar = !!control.bipolar;
        control.hide_label = !!control.hide_label;
        control.text = String(control.text !== undefined ? control.text : 'Text');
        control.font_size = Math.max(6, Math.min(256, Number(control.font_size) || 24));
        control.text_align = ['left', 'center', 'right'].includes(control.text_align)
          ? control.text_align : 'left';
        control.bold = !!control.bold;
        control.midi = Object.assign(defaultMidi(), control.midi || {});
        control.bindings = Array.isArray(control.bindings) ? control.bindings : [];
        for (const binding of control.bindings) normalizeBinding(binding);
        control.rows = Math.max(1, Math.min(8, Math.round(Number(control.rows) || 1)));
        control.cols = Math.max(1, Math.min(8, Math.round(Number(control.cols) || 1)));
        let cells = Array.isArray(control.cells) ? control.cells : [];
        if (!cells.length) {
          const seed = emptyCell(control.value);
          seed.midi = Object.assign(defaultMidi(), control.midi || {});
          seed.bindings = Array.isArray(control.bindings) ? control.bindings : [];
          if (Array.isArray(control.actions)) seed.actions = control.actions;
          cells = [seed];
        }
        delete control.actions;
        const wanted = control.rows * control.cols;
        while (cells.length < wanted) cells.push(emptyCell(0));
        if (cells.length > wanted) cells.length = wanted;
        for (let ci = 0; ci < cells.length; ++ci) {
          let cell = cells[ci];
          if (!cell || typeof cell !== 'object') {
            cell = emptyCell(0);
            cells[ci] = cell;
          }
          cell.label = String(cell.label || '');
          cell.actions = Array.isArray(cell.actions) ? cell.actions : [];
          cell.value = Math.max(0, Math.min(1, Number(cell.value) || 0));
          cell.midi = Object.assign(defaultMidi(), cell.midi || {});
          cell.bindings = Array.isArray(cell.bindings) ? cell.bindings : [];
          for (const binding of cell.bindings) normalizeBinding(binding);
          for (const action of cell.actions) {
            action.layer = Math.max(0, Number(action.layer) || 0);
            action.column = Math.max(0, Number(action.column) || 0);
            action.clip_id = Number(action.clip_id) || 0;
          }
        }
        control.cells = cells;
        if (control.type !== 'matrix_button') {
          control.value = cells[0].value;
          control.midi = clone(cells[0].midi);
          control.bindings = cells[0].bindings;
        }
        control.piano = Object.assign(defaultPiano(), control.piano || {});
      }
    }
    config.next_layout_id = Math.max(Number(config.next_layout_id) || 1, maxLayout + 1);
    config.next_control_id = Math.max(Number(config.next_control_id) || 1, maxControl + 1);
    if (!config.layouts.some((l) => l.id === config.active_layout)) {
      config.active_layout = config.layouts[0].id;
    }
  }

  function updateLayoutControls() {
    const select = $('layoutSelect');
    select.innerHTML = '';
    if (!config) return;
    for (const layout of config.layouts) {
      const option = document.createElement('option');
      option.value = String(layout.id);
      option.textContent = layout.name;
      select.appendChild(option);
    }
    select.value = String(config.active_layout);
    const layout = activeLayout();
    if (!layout) return;
    $('layoutWidth').value = layout.width;
    $('layoutHeight').value = layout.height;
    $('layoutBackground').value = layout.background || '#101214';
    $('layoutGrid').value = layout.grid;
    $('layoutSnap').checked = !!layout.snap;
  }

  function updateCanvasScale() {
    const layout = activeLayout();
    if (!layout) return;
    const vw = Math.max(120, viewportEl.clientWidth);
    const vh = Math.max(120, viewportEl.clientHeight);
    const scale = Math.max(0.05, Math.min((vw - 48) / layout.width, (vh - 48) / layout.height));
    const offsetX = Math.max(8, (vw - layout.width * scale) * 0.5);
    const offsetY = Math.max(8, (vh - layout.height * scale) * 0.5);
    canvasEl.style.width = layout.width + 'px';
    canvasEl.style.height = layout.height + 'px';
    canvasEl.style.transform = `translate(${offsetX}px, ${offsetY}px) scale(${scale})`;
    canvasEl.style.background = layout.background || '#101214';
    if (layout.snap) {
      canvasEl.style.backgroundImage =
        'linear-gradient(rgba(255,255,255,.04) 1px, transparent 1px),' +
        'linear-gradient(90deg, rgba(255,255,255,.04) 1px, transparent 1px)';
      canvasEl.style.backgroundSize = `${layout.grid}px ${layout.grid}px`;
    } else {
      canvasEl.style.backgroundImage = 'none';
    }
  }

  function controlValue(control, cellIndex) {
    const live = serverState.live && serverState.live.values;
    const idx = Number.isFinite(Number(cellIndex)) ? Number(cellIndex) : 0;
    const key = String(control.id * 256 + idx);
    if (live && Object.prototype.hasOwnProperty.call(live, key)) {
      const v = Number(live[key]);
      if (Number.isFinite(v)) return Math.max(0, Math.min(1, v));
    }
    if (Array.isArray(control.cells) && control.cells[idx]) {
      const v = Number(control.cells[idx].value);
      if (Number.isFinite(v)) return Math.max(0, Math.min(1, v));
    }
    return Math.max(0, Math.min(1, Number(control.value) || 0));
  }

  function buildPianoKeys(container, piano) {
    const start = Math.max(0, Math.min(127, Number(piano.start_note) || 48));
    const octaves = Math.max(1, Math.min(8, Number(piano.octaves) || 4));
    const end = Math.min(127, start + octaves * 12);
    for (let note = start; note <= end; ++note) {
      const pc = note % 12;
      const isBlack = pc === 1 || pc === 3 || pc === 6 || pc === 8 || pc === 10;
      if (isBlack) {
        const key = document.createElement('div');
        key.className = 'pkey black';
        container.appendChild(key);
      } else {
        const key = document.createElement('div');
        key.className = 'pkey';
        container.appendChild(key);
      }
    }
  }

  function renderCanvas() {
    const layout = activeLayout();
    canvasEl.innerHTML = '';
    if (!layout) return;
    updateCanvasScale();
    for (const control of layout.controls) {
      const el = document.createElement('div');
      el.className = 'dctrl' + (control.id === selectedId ? ' selected' : '') +
        (control.type === 'text' ? ' text-control' : '');
      el.dataset.id = String(control.id);
      el.style.left = control.x + 'px';
      el.style.top = control.y + 'px';
      el.style.width = control.width + 'px';
      el.style.height = control.height + 'px';
      const controlMinLogical = Math.min(Number(control.width) || 140,
        Number(control.height) || 140);
      const padLogical = control.type === 'rotary'
        ? Math.max(1, controlMinLogical * 0.02)
        : Math.max(4, controlMinLogical * 0.07);
      el.style.setProperty('--pad', padLogical.toFixed(1) + 'px');
      el.style.setProperty('--title-h', '0px');
      const value = controlValue(control, 0);
      el.style.setProperty('--c', control.color || '#80FFD2');
      el.style.setProperty('--v', (value * 100).toFixed(1) + '%');
      el.style.setProperty('--deg', (-135 + 270 * value).toFixed(1) + 'deg');
      const rows = Math.max(1, Math.min(8, Number(control.rows) || 1));
      const cols = Math.max(1, Math.min(8, Number(control.cols) || 1));
      const multiGrid = rows > 1 || cols > 1;
      if (control.type === 'rotary' || control.type === 'fader_x' || control.type === 'fader_y') {
        if (!multiGrid) {
          if (control.type === 'rotary') {
            const wrap = document.createElement('div');
            wrap.className = 'rot-wrap';
            const dial = document.createElement('div');
            dial.className = 'rot-dial';
            const innerW = Math.max(10, (Number(control.width) || 140) - padLogical * 2);
            const innerH = Math.max(10, (Number(control.height) || 140) - padLogical * 2 - 16);
            const dialSize = Math.max(8, Math.min(innerW, innerH) * 0.94);
            dial.style.width = dialSize.toFixed(1) + 'px';
            dial.style.height = dialSize.toFixed(1) + 'px';
            wrap.appendChild(dial);
            const val = document.createElement('div');
            val.className = 'rot-val';
            val.textContent = Math.round(value * 100) + '%';
            wrap.appendChild(val);
            el.appendChild(wrap);
          } else if (control.type === 'fader_x') {
            const body = document.createElement('div');
            body.className = 'fx-body';
            body.innerHTML = '<div class="fx-track"><div class="fx-fill"></div></div><div class="fx-handle"></div>';
            el.appendChild(body);
            const val = document.createElement('div');
            val.className = 'rot-val';
            val.textContent = Math.round(value * 100) + '%';
            el.appendChild(val);
          } else {
            const body = document.createElement('div');
            body.className = 'fy-body';
            body.innerHTML = '<div class="fy-track"><div class="fy-fill"></div></div><div class="fy-handle"></div>';
            el.appendChild(body);
            const val = document.createElement('div');
            val.className = 'rot-val';
            val.textContent = Math.round(value * 100) + '%';
            el.appendChild(val);
          }
        } else {
          const grid = document.createElement('div');
          grid.className = 'ctrl-grid';
          grid.style.gridTemplateColumns = `repeat(${cols}, 1fr)`;
          grid.style.gridTemplateRows = `repeat(${rows}, 1fr)`;
          const gridMin = Math.min(Number(control.width) || 140, Number(control.height) || 140);
          const gridGap = control.type === 'rotary'
            ? Math.max(0.75, gridMin * 0.006)
            : Math.max(1.5, gridMin * 0.025);
          grid.style.gap = gridGap.toFixed(1) + 'px';
          const cellW = Math.max(10, ((Number(control.width) || 140) - padLogical * 2 -
            gridGap * (cols - 1)) / cols);
          const cellH = Math.max(10, ((Number(control.height) || 140) - padLogical * 2 -
            gridGap * (rows - 1)) / rows);
          const rotaryDialSize = Math.max(8, Math.min(cellW, cellH - 11) * 0.94);
          const cells = Array.isArray(control.cells) ? control.cells : [];
          for (let idx = 0; idx < rows * cols; ++idx) {
            const cell = cells[idx] || emptyCell(0);
            const cv = controlValue(control, idx);
            const mini = document.createElement('div');
            mini.className = 'mini-cell';
            if (control.type === 'rotary') {
              const dial = document.createElement('div');
              dial.className = 'mini-dial';
              dial.style.setProperty('--deg', (-135 + 270 * cv).toFixed(1) + 'deg');
              dial.style.width = rotaryDialSize.toFixed(1) + 'px';
              dial.style.height = rotaryDialSize.toFixed(1) + 'px';
              mini.appendChild(dial);
            } else if (control.type === 'fader_x') {
              const body = document.createElement('div');
              body.className = 'fx-body';
              body.style.setProperty('--v', (cv * 100).toFixed(1) + '%');
              body.innerHTML = '<div class="fx-track"><div class="fx-fill"></div></div><div class="fx-handle"></div>';
              mini.appendChild(body);
            } else {
              const body = document.createElement('div');
              body.className = 'fy-body';
              body.style.setProperty('--v', (cv * 100).toFixed(1) + '%');
              body.innerHTML = '<div class="fy-track"><div class="fy-fill"></div></div><div class="fy-handle"></div>';
              mini.appendChild(body);
            }
            const val = document.createElement('div');
            val.className = 'mini-val';
            val.textContent = Math.round(cv * 100) + '%';
            mini.appendChild(val);
            grid.appendChild(mini);
          }
          el.appendChild(grid);
        }
      } else if (control.type === 'matrix_button') {
        const body = document.createElement('div');
        body.className = 'matrix-body';
        const rows = Math.max(1, Math.min(8, Number(control.rows) || 1));
        const cols = Math.max(1, Math.min(8, Number(control.cols) || 1));
        const cells = Array.isArray(control.cells) ? control.cells : [];
        if (rows === 1 && cols === 1) {
          const mini = document.createElement('div');
          mini.className = 'mini-matrix-cell';
          const cell = cells[0] || { label: '', actions: [] };
          if (cell.actions && cell.actions.length) mini.style.background = 'color-mix(in srgb, var(--c) 22%, transparent)';
          body.style.gridTemplateColumns = '1fr';
          body.style.gridTemplateRows = '1fr';
          body.appendChild(mini);
        } else {
          body.style.gridTemplateColumns = `repeat(${cols}, 1fr)`;
          body.style.gridTemplateRows = `repeat(${rows}, 1fr)`;
          for (let idx = 0; idx < rows * cols; ++idx) {
            const cell = cells[idx] || { label: '', actions: [] };
            const mini = document.createElement('div');
            mini.className = 'mini-matrix-cell' +
              ((cell.actions && cell.actions.length) ? '' : ' empty') +
              ((control.id === selectedId && idx === selectedCellIndex) ? ' selected' : '');
            body.appendChild(mini);
          }
        }
        el.appendChild(body);
      } else if (control.type === 'text') {
        const view = document.createElement('div');
        view.className = 'text-view';
        view.textContent = control.text || '';
        view.style.fontSize = (Number(control.font_size) || 24) + 'px';
        view.style.color = control.color || '#E8EEF2';
        view.style.fontWeight = control.bold ? '700' : '400';
        const align = control.text_align === 'center' ? 'center'
          : (control.text_align === 'right' ? 'right' : 'left');
        view.style.textAlign = align;
        view.style.justifyContent = align === 'center' ? 'center'
          : (align === 'right' ? 'flex-end' : 'flex-start');
        el.appendChild(view);
      } else if (control.type === 'piano') {
        const body = document.createElement('div');
        body.className = 'piano-body';
        buildPianoKeys(body, control.piano || defaultPiano());
        el.appendChild(body);
      }
      const handle = document.createElement('div');
      handle.className = 'resize-handle';
      handle.title = 'Drag to resize';
      el.appendChild(handle);
      el.addEventListener('mousedown', (ev) => {
        if (ev.button !== 0) return;
        const mode = ev.target.classList.contains('resize-handle') ? 'resize' : 'move';
        beginDrag(ev, control, mode);
      });
      canvasEl.appendChild(el);
    }
  }

  function beginDrag(ev, control, mode) {
    ev.preventDefault();
    ev.stopPropagation();
    selectedId = control.id;
    updateInspector();
    renderCanvas();
    const layout = activeLayout();
    if (!layout) return;
    const rect = canvasEl.getBoundingClientRect();
    const scale = Math.max(0.0001, rect.width / layout.width);
    const start = {
      clientX: ev.clientX,
      clientY: ev.clientY,
      x: Number(control.x) || 0,
      y: Number(control.y) || 0,
      w: Number(control.width) || 140,
      h: Number(control.height) || 140
    };
    function onMove(moveEv) {
      const dx = (moveEv.clientX - start.clientX) / scale;
      const dy = (moveEv.clientY - start.clientY) / scale;
      const grid = layout.snap ? Math.max(1, Number(layout.grid) || 1) : 1;
      const snap = (v) => Math.round(v / grid) * grid;
      if (mode === 'move') {
        control.x = snap(Math.max(0, Math.min(layout.width - control.width, start.x + dx)));
        control.y = snap(Math.max(0, Math.min(layout.height - control.height, start.y + dy)));
      } else {
        control.width = Math.max(30, snap(start.w + dx));
        control.height = Math.max(30, snap(start.h + dy));
        control.width = Math.min(control.width, layout.width - control.x);
        control.height = Math.min(control.height, layout.height - control.y);
      }
      const el = canvasEl.querySelector(`.dctrl[data-id="${control.id}"]`);
      if (el) {
        el.style.left = control.x + 'px';
        el.style.top = control.y + 'px';
        el.style.width = control.width + 'px';
        el.style.height = control.height + 'px';
      }
      $('propX').value = Math.round(control.x);
      $('propY').value = Math.round(control.y);
      $('propW').value = Math.round(control.width);
      $('propH').value = Math.round(control.height);
    }
    function onUp() {
      window.removeEventListener('mousemove', onMove);
      window.removeEventListener('mouseup', onUp);
      markDirty();
      renderAll();
    }
    window.addEventListener('mousemove', onMove);
    window.addEventListener('mouseup', onUp);
  }

  function targetLabel(target) {
    const found = (serverState.catalog.targets || []).find((t) => t.id === target);
    return found ? found.label : target;
  }

  function bindTargetSelect(select, binding) {
    select.innerHTML = '';
    const targets = serverState.catalog.targets || [];
    if (!binding.target) {
      const option = document.createElement('option');
      option.value = '';
      option.textContent = '— select target —';
      select.appendChild(option);
    }
    let found = false;
    for (const target of targets) {
      const option = document.createElement('option');
      option.value = target.id;
      option.textContent = target.label + '  [' + target.id + ']';
      select.appendChild(option);
      if (target.id === binding.target) found = true;
    }
    if (binding.target && !found) {
      const option = document.createElement('option');
      option.value = binding.target;
      option.textContent = '(missing) ' + binding.target;
      select.appendChild(option);
    }
    select.value = binding.target || '';
  }

  function selectedCellBindings(control) {
    const cell = selectedMatrixCell(control);
    if (!cell) return [];
    if (!Array.isArray(cell.bindings)) cell.bindings = [];
    return cell.bindings;
  }

  function selectedMidiTarget(control) {
    if (!control) return null;
    if (control.type === 'matrix_button') return control;
    return selectedMatrixCell(control) || control;
  }

  function renderBindings(control) {
    const list = $('bindingsList');
    list.innerHTML = '';
    const bindings = selectedCellBindings(control);
    bindings.forEach((binding, index) => {
      const box = document.createElement('div');
      box.className = 'binding';
      const head = document.createElement('div');
      head.className = 'head';
      const title = document.createElement('span');
      title.textContent = 'Binding ' + (index + 1);
      const remove = document.createElement('button');
      remove.textContent = 'Remove';
      remove.addEventListener('click', () => {
        bindings.splice(index, 1);
        markDirty();
        renderBindings(control);
      });
      head.appendChild(title);
      head.appendChild(remove);
      box.appendChild(head);
      const targetField = document.createElement('div');
      targetField.className = 'field';
      const targetLabelEl = document.createElement('label');
      targetLabelEl.textContent = 'Target Parameter';
      const targetSelect = document.createElement('select');
      targetSelect.className = 'binding-target';
      bindTargetSelect(targetSelect, binding);
      targetSelect.addEventListener('change', () => {
        binding.target = targetSelect.value;
        const info = (serverState.catalog.targets || []).find((t) => t.id === binding.target);
        if (info) {
          binding.min = Number(info.min) || 0;
          binding.max = Number(info.max) || 1;
          if (binding.min === binding.max) binding.max = binding.min + 1;
          markDirty();
          renderBindings(control);
        } else {
          markDirty();
        }
      });
      targetField.appendChild(targetLabelEl);
      targetField.appendChild(targetSelect);
      box.appendChild(targetField);
      const rangeRow = document.createElement('div');
      rangeRow.className = 'row2';
      const minField = document.createElement('div');
      minField.className = 'field';
      minField.innerHTML = '<label>Min</label>';
      const minInput = document.createElement('input');
      minInput.type = 'number';
      minInput.step = 'any';
      minInput.value = binding.min;
      minInput.addEventListener('input', () => {
        const v = parseFloat(minInput.value);
        if (Number.isFinite(v)) { binding.min = v; markDirty(); }
      });
      minField.appendChild(minInput);
      const maxField = document.createElement('div');
      maxField.className = 'field';
      maxField.innerHTML = '<label>Max</label>';
      const maxInput = document.createElement('input');
      maxInput.type = 'number';
      maxInput.step = 'any';
      maxInput.value = binding.max;
      maxInput.addEventListener('input', () => {
        const v = parseFloat(maxInput.value);
        if (Number.isFinite(v)) { binding.max = v; markDirty(); }
      });
      maxField.appendChild(maxInput);
      rangeRow.appendChild(minField);
      rangeRow.appendChild(maxField);
      box.appendChild(rangeRow);
      const curveField = document.createElement('div');
      curveField.className = 'field';
      const curveLabel = document.createElement('label');
      curveLabel.textContent = 'Curve';
      const curveSelect = document.createElement('select');
      for (const [value, label] of [['linear', 'Linear'], ['ease_in', 'Ease In'], ['ease_out', 'Ease Out'], ['ease_in_out', 'Ease In-Out']]) {
        const option = document.createElement('option');
        option.value = value;
        option.textContent = label;
        curveSelect.appendChild(option);
      }
      curveSelect.value = binding.curve || 'linear';
      curveSelect.addEventListener('change', () => {
        binding.curve = curveSelect.value;
        markDirty();
      });
      curveField.appendChild(curveLabel);
      curveField.appendChild(curveSelect);
      box.appendChild(curveField);
      list.appendChild(box);
    });
  }

  function selectedMatrixCell(control) {
    if (!control) return null;
    const rows = Math.max(1, Math.min(8, Number(control.rows) || 1));
    const cols = Math.max(1, Math.min(8, Number(control.cols) || 1));
    const count = rows * cols;
    selectedCellIndex = Math.max(0, Math.min(count - 1, Number(selectedCellIndex) || 0));
    if (!Array.isArray(control.cells)) control.cells = [];
    while (control.cells.length < count) control.cells.push(emptyCell(0));
    if (control.cells.length > count) control.cells.length = count;
    return control.cells[selectedCellIndex];
  }

  function resizeMatrixCells(control, rows, cols) {
    const count = rows * cols;
    if (!Array.isArray(control.cells)) control.cells = [];
    while (control.cells.length < count) control.cells.push(emptyCell(0));
    if (control.cells.length > count) control.cells.length = count;
  }

  function populateCellSelector(control, selectEl, labelEl, itemName) {
    const rows = Math.max(1, Math.min(8, Number(control.rows) || 1));
    const cols = Math.max(1, Math.min(8, Number(control.cols) || 1));
    selectedMatrixCell(control);
    selectEl.innerHTML = '';
    for (let idx = 0; idx < rows * cols; ++idx) {
      const cell = control.cells[idx] || emptyCell(0);
      const option = document.createElement('option');
      option.value = String(idx);
      const r = Math.floor(idx / cols) + 1;
      const c = (idx % cols) + 1;
      option.textContent = `R${r} C${c}` + (cell.label ? ' · ' + cell.label : ' · ' + itemName + ' ' + (idx + 1));
      selectEl.appendChild(option);
    }
    selectEl.value = String(selectedCellIndex);
    const currentCell = selectedMatrixCell(control);
    labelEl.value = currentCell ? (currentCell.label || '') : '';
  }

  function renderMatrixGrid(control) {
    const grid = $('matrixGrid');
    grid.innerHTML = '';
    const cell = selectedMatrixCell(control);
    const actions = cell ? cell.actions : [];
    const layers = serverState.catalog.layers || [];
    for (const layer of layers) {
      for (const column of (layer.columns || [])) {
        const cellEl = document.createElement('div');
        cellEl.className = 'mcell';
        const active = actions.some((a) => a.layer === layer.index && a.column === column.index);
        if (active) cellEl.classList.add('active');
        if (!column.present) cellEl.classList.add('empty-cell');
        const line1 = document.createElement('div');
        line1.textContent = 'L' + (layer.index + 1) + ' C' + (column.index + 1);
        const line2 = document.createElement('small');
        line2.textContent = column.present ? (column.clip_name || 'Clip') : 'empty';
        cellEl.title = (column.present ? (column.clip_name || 'Clip') : 'Empty cell') + ' — ' + (layer.name || '');
        cellEl.appendChild(line1);
        cellEl.appendChild(line2);
        if (column.present) {
          cellEl.addEventListener('click', () => {
            const targetCell = selectedMatrixCell(control);
            if (!targetCell) return;
            const existingIndex = targetCell.actions.findIndex((a) => a.layer === layer.index && a.column === column.index);
            if (existingIndex >= 0) targetCell.actions.splice(existingIndex, 1);
            else targetCell.actions.push({ layer: layer.index, column: column.index, clip_id: Number(column.clip_id) || 0 });
            markDirty();
            renderMatrixGrid(control);
            updateMatrixSelection(control);
            renderCanvas();
          });
        }
        grid.appendChild(cellEl);
      }
    }
    if (!layers.length) {
      const hint = document.createElement('div');
      hint.className = 'hint';
      hint.textContent = 'No layers available.';
      grid.appendChild(hint);
    }
  }

  function updateMatrixSelection(control) {
    const el = $('matrixSelection');
    const cell = selectedMatrixCell(control);
    const actions = cell ? cell.actions : [];
    const rows = Math.max(1, Number(control.rows) || 1);
    const cols = Math.max(1, Number(control.cols) || 1);
    const row = Math.floor(selectedCellIndex / cols) + 1;
    const col = (selectedCellIndex % cols) + 1;
    if (!actions.length) {
      el.textContent = `Button ${selectedCellIndex + 1} (R${row} C${col}): no targets selected.`;
      return;
    }
    el.textContent = `Button ${selectedCellIndex + 1} (R${row} C${col}) triggers: ` + actions.map((a) => {
      let name = '';
      const layers = serverState.catalog.layers || [];
      const layer = layers.find((l) => l.index === a.layer);
      if (layer) {
        const colData = (layer.columns || []).find((c) => c.index === a.column);
        if (colData && colData.clip_name) name = ' (' + colData.clip_name + ')';
      }
      return 'L' + (a.layer + 1) + ' C' + (a.column + 1) + name;
    }).join(', ');
    void rows;
    void cols;
  }

  function fillDeviceSelect(select, current) {
    select.innerHTML = '';
    const anyOption = document.createElement('option');
    anyOption.value = '';
    anyOption.textContent = 'Any Device';
    select.appendChild(anyOption);
    const devices = (serverState.midi && serverState.midi.devices) || [];
    let found = false;
    for (const device of devices) {
      const option = document.createElement('option');
      option.value = device;
      option.textContent = device;
      select.appendChild(option);
      if (device === current) found = true;
    }
    if (current && !found) {
      const option = document.createElement('option');
      option.value = current;
      option.textContent = current + ' (not connected)';
      select.appendChild(option);
    }
    select.value = current || '';
  }

  function fillChannelSelect(select, current) {
    select.innerHTML = '';
    const omni = document.createElement('option');
    omni.value = '-1';
    omni.textContent = 'Omni (All)';
    select.appendChild(omni);
    for (let ch = 0; ch < 16; ++ch) {
      const option = document.createElement('option');
      option.value = String(ch);
      option.textContent = 'Ch ' + (ch + 1);
      select.appendChild(option);
    }
    select.value = String(Number.isFinite(Number(current)) ? Number(current) : -1);
  }

  function updateDeviceOptions() {
    const control = selectedControl();
    if (!control) return;
    const midiTarget = selectedMidiTarget(control) || control;
    fillDeviceSelect($('midiDevice'), midiTarget.midi.device || '');
    fillChannelSelect($('midiChannel'), midiTarget.midi.channel);
    fillDeviceSelect($('pianoDevice'), control.piano.device || '');
    fillChannelSelect($('pianoChannel'), control.piano.channel);
  }

  function updateInspector() {
    const control = selectedControl();
    $('inspectorEmpty').hidden = !!control;
    $('inspector').hidden = !control;
    if (!control) {
      lastInspectorControlId = null;
      return;
    }
    if (lastInspectorControlId !== control.id) {
      lastInspectorControlId = control.id;
      selectedCellIndex = 0;
    }
    $('inspectorTitle').textContent = control.label || 'Control';
    $('propLabel').value = control.label || '';
    $('propType').value = control.type;
    $('propId').value = control.id;
    $('propX').value = Math.round(control.x);
    $('propY').value = Math.round(control.y);
    $('propW').value = Math.round(control.width);
    $('propH').value = Math.round(control.height);
    $('propColor').value = control.color || '#80FFD2';
    $('propValue').value = control.value;
    $('propBipolar').checked = !!control.bipolar;
    $('propHideLabel').checked = !!control.hide_label;

    const isMatrix = control.type === 'matrix_button';
    const isPiano = control.type === 'piano';
    const isText = control.type === 'text';
    const isSlider = !isMatrix && !isPiano && !isText;
    $('propNameField').hidden = true;
    $('propValueField').hidden = !isSlider;
    $('propBipolarField').hidden = true;
    $('propHideLabelField').hidden = true;
    $('controlGridSection').hidden = !isSlider;
    $('groupSection').hidden = !isSlider;
    $('matrixSection').hidden = !isMatrix;
    $('pianoSection').hidden = !isPiano;
    $('textSection').hidden = !isText;
    $('midiSection').hidden = isPiano || isText;
    if (isText) {
      $('textContent').value = control.text || '';
      $('textFontSize').value = control.font_size;
      $('textAlign').value = control.text_align || 'left';
      $('textBold').checked = !!control.bold;
    }
    if (isSlider) {
      selectedMatrixCell(control);
      $('propValue').value = control.cells[selectedCellIndex].value;
      $('gridRows').value = control.rows;
      $('gridCols').value = control.cols;
      populateCellSelector(control, $('gridCellSelect'), $('gridCellLabel'), 'Control');
      renderBindings(control);
    }
    if (isMatrix) {
      const rows = Math.max(1, Math.min(8, Number(control.rows) || 1));
      const cols = Math.max(1, Math.min(8, Number(control.cols) || 1));
      $('matrixRows').value = rows;
      $('matrixCols').value = cols;
      populateCellSelector(control, $('matrixCellSelect'), $('matrixCellLabel'), 'Button');
      renderMatrixGrid(control);
      updateMatrixSelection(control);
    }
    if (isPiano) {
      $('pianoStart').value = control.piano.start_note;
      $('pianoOctaves').value = control.piano.octaves;
      fillChannelSelect($('pianoChannel'), control.piano.channel);
      fillDeviceSelect($('pianoDevice'), control.piano.device || '');
    }
    updateDeviceOptions();
    const midiTarget = selectedMidiTarget(control);
    const midi = midiTarget.midi;
    $('midiEnabled').checked = !!midi.enabled;
    $('midiMessage').value = midi.message === 'note' ? 'note' : 'cc';
    $('midiNumber').value = midi.number;
    $('midiInvert').checked = !!midi.invert;
  }

  function renderAll() {
    if (!config) return;
    updateLayoutControls();
    updateCanvasScale();
    renderCanvas();
    updateInspector();
  }

  function createControl(type) {
    const layout = activeLayout();
    if (!layout) return null;
    const grid = Math.max(1, Number(layout.grid) || 16);
    const defs = {
      rotary: { label: 'Rotary', color: '#80FFD2', width: 220, height: 240, value: 0 },
      fader_x: { label: 'Fader X', color: '#FF9F0A', width: 360, height: 130, value: 0.5 },
      fader_y: { label: 'Fader Y', color: '#4FE6DA', width: 140, height: 360, value: 0.5 },
      matrix_button: { label: 'Matrix Button', color: '#FF5A7A', width: 200, height: 140, value: 0 },
      piano: { label: 'Piano Keyboard', color: '#B18CFF', width: 720, height: 240, value: 0 },
      text: { label: 'Text', color: '#E8EEF2', width: 320, height: 72, value: 0 }
    }[type] || { label: 'Control', color: '#80FFD2', width: 200, height: 140, value: 0 };
    const index = layout.controls.length;
    const x = Math.min(layout.width - defs.width, grid * 2 + (index % 4) * grid * 10);
    const y = Math.min(layout.height - defs.height, grid * 2 + Math.floor(index / 4) * grid * 10);
    return {
      id: nextControlId(),
      type,
      label: defs.label,
      color: defs.color,
      x: Math.max(0, x),
      y: Math.max(0, y),
      width: Math.min(defs.width, layout.width),
      height: Math.min(defs.height, layout.height),
      value: defs.value,
      bipolar: false,
      hide_label: false,
      text: type === 'text' ? 'Text' : '',
      font_size: 24,
      text_align: 'left',
      bold: false,
      midi: defaultMidi(),
      bindings: [],
      rows: 1,
      cols: 1,
      cells: [emptyCell(defs.value)],
      piano: defaultPiano()
    };
  }

  function selectControl(id) {
    selectedId = id;
    updateInspector();
    renderCanvas();
  }

  function duplicateSelectedControl() {
    const control = selectedControl();
    const layout = activeLayout();
    if (!control || !layout) return;
    const copy = clone(control);
    copy.id = nextControlId();
    copy.label = (control.label || 'Control') + ' Copy';
    const grid = layout.snap ? Math.max(1, Number(layout.grid) || 16) : 16;
    copy.x = Math.min(layout.width - copy.width, control.x + grid * 2);
    copy.y = Math.min(layout.height - copy.height, control.y + grid * 2);
    layout.controls.push(copy);
    selectedId = copy.id;
    markDirty();
    renderAll();
  }

  function deleteSelectedControl() {
    const control = selectedControl();
    const layout = activeLayout();
    if (!control || !layout) return;
    layout.controls = layout.controls.filter((c) => c.id !== control.id);
    selectedId = null;
    markDirty();
    renderAll();
  }

  function updateCatalogUI() {
    const control = selectedControl();
    if (!control) return;
    if (control.type !== 'matrix_button') {
      const list = $('bindingsList');
      if (list && !list.contains(document.activeElement)) renderBindings(control);
      else if (list) {
        const bindings = selectedCellBindings(control);
        for (const select of list.querySelectorAll('select.binding-target')) {
          const index = Array.from(list.children).indexOf(select.closest('.binding'));
          if (index >= 0 && bindings[index]) bindTargetSelect(select, bindings[index]);
        }
      }
    } else {
      renderMatrixGrid(control);
      updateMatrixSelection(control);
    }
    const devices = (serverState.midi && serverState.midi.devices) || [];
    const midiTarget = selectedMidiTarget(control) || control;
    const currentDevice = midiTarget.midi.device || '';
    if (document.activeElement !== $('midiDevice')) {
      fillDeviceSelect($('midiDevice'), currentDevice);
    }
    void devices;
  }

  function handleLearningPoll(data) {
    const midi = data.midi || {};
    const learning = !!midi.learning;
    const controlId = Number(midi.learn_control) || 0;
    const cellIndex = Math.max(0, Number(midi.learn_cell) || 0);
    if (learning) {
      wasLearning = true;
      learnControlId = controlId;
      learnCellIndex = cellIndex;
      $('learnStatus').textContent = controlId === selectedId
        ? 'Listening for hardware MIDI… move a knob or press a pad.'
        : 'MIDI Learn active for another control.';
      return;
    }
    if (wasLearning) {
      wasLearning = false;
      $('learnStatus').textContent = 'MIDI mapping captured.';
      const serverControl = findServerControl(learnControlId);
      const localControl = findControl(learnControlId);
      if (serverControl && localControl) {
        if (localControl.type === 'matrix_button') {
          localControl.midi = clone(serverControl.midi);
        } else {
          while (localControl.cells.length <= learnCellIndex) localControl.cells.push(emptyCell(0));
          const serverCell = serverControl.cells && serverControl.cells[learnCellIndex];
          if (serverCell) localControl.cells[learnCellIndex].midi = clone(serverCell.midi);
          if (learnCellIndex === 0) {
            localControl.midi = clone(localControl.cells[0].midi);
            localControl.bindings = localControl.cells[0].bindings;
            localControl.value = localControl.cells[0].value;
          }
        }
        // learn already updated RONA; keep other local edits dirty
        if (selectedId === localControl.id) {
          updateDeviceOptions();
          const midiTarget = selectedMidiTarget(localControl) || localControl;
          $('midiEnabled').checked = !!midiTarget.midi.enabled;
          $('midiMessage').value = midiTarget.midi.message === 'note' ? 'note' : 'cc';
          $('midiNumber').value = midiTarget.midi.number;
          $('midiInvert').checked = !!midiTarget.midi.invert;
        }
      }
    } else if ($('learnStatus').textContent.startsWith('Listening')) {
      $('learnStatus').textContent = '';
    }
  }

  function findServerControl(id) {
    if (!serverState.dashboard || !Array.isArray(serverState.dashboard.layouts)) return null;
    for (const layout of serverState.dashboard.layouts) {
      for (const control of layout.controls || []) {
        if (Number(control.id) === Number(id)) return control;
      }
    }
    return null;
  }

  function loadState(resetConfig) {
    return fetch('/api/state', { cache: 'no-store' })
      .then((response) => response.json())
      .then((data) => {
        const previousCatalog = JSON.stringify(serverState.catalog || {});
        const previousDevices = JSON.stringify((serverState.midi && serverState.midi.devices) || []);
        serverState = data;
        lastServerDashboardJson = JSON.stringify(data.dashboard);
        if (resetConfig || !config) {
          config = clone(data.dashboard);
          normalizeClientConfig();
          dirty = false;
          if (selectedId && !findControl(selectedId)) selectedId = null;
        } else if (!dirty && JSON.stringify(data.dashboard) !== JSON.stringify(config)) {
          config = clone(data.dashboard);
          normalizeClientConfig();
          if (selectedId && !findControl(selectedId)) selectedId = null;
        }
        const protocolOk = checkProtocol(data);
        if (protocolOk) setStatus('Connected to RONA', 'ok');
        updateDeviceOptions();
        renderAll();
        handleLearningPoll(data);
        if (resetConfig) {
          const selectedWas = selectedId;
          selectedId = selectedWas && findControl(selectedWas) ? selectedWas : null;
          updateInspector();
          renderCanvas();
        }
        void previousCatalog;
        void previousDevices;
      })
      .catch(() => {
        setStatus('Disconnected from RONA — is the project open?', 'err');
      });
  }

  function pollState() {
    fetch('/api/state', { cache: 'no-store' })
      .then((response) => response.json())
      .then((data) => {
        const serverChanged = JSON.stringify(data.dashboard) !== lastServerDashboardJson;
        const prevDevices = JSON.stringify((serverState.midi && serverState.midi.devices) || []);
        serverState.catalog = data.catalog;
        serverState.midi = data.midi;
        serverState.live = data.live;
        if (serverChanged) {
          serverState.dashboard = data.dashboard;
          lastServerDashboardJson = JSON.stringify(data.dashboard);
          if (!dirty && config) {
            config = clone(data.dashboard);
            normalizeClientConfig();
            updateLayoutControls();
            if (selectedId && !findControl(selectedId)) selectedId = null;
            renderCanvas();
            updateInspector();
          }
        }
        const newDevices = JSON.stringify((data.midi && data.midi.devices) || []);
        if (newDevices !== prevDevices) updateDeviceOptions();
        updateCatalogUI();
        handleLearningPoll(data);
      })
      .catch(() => {});
  }

  function applyConfig() {
    if (!config) return;
    normalizeClientConfig();
    setStatus('Applying to RONA…');
    fetch('/api/dashboard', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(config)
    })
      .then((response) => response.json())
      .then((result) => {
        if (result.ok) {
          dirty = false;
          loadState(true);
        } else {
          setStatus('Apply failed: ' + (result.error || 'unknown error'), 'err');
        }
      })
      .catch((error) => setStatus('Apply failed: ' + error, 'err'));
  }

  function exportConfig() {
    normalizeClientConfig();
    const blob = new Blob([JSON.stringify(config, null, 2)], { type: 'application/json' });
    const link = document.createElement('a');
    link.href = URL.createObjectURL(blob);
    link.download = 'rona-dashboard-layouts.json';
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 1000);
  }

  function importConfig(file) {
    const reader = new FileReader();
    reader.onload = () => {
      try {
        const parsed = JSON.parse(String(reader.result));
        const candidate = parsed && parsed.dashboard ? parsed.dashboard : parsed;
        if (!candidate || !Array.isArray(candidate.layouts)) throw new Error('No layouts array found');
        config = clone(candidate);
        normalizeClientConfig();
        selectedId = null;
        markDirty();
        renderAll();
        setStatus('Imported JSON — click Apply to RONA');
      } catch (error) {
        setStatus('Import failed: ' + error.message, 'err');
      }
    };
    reader.readAsText(file);
  }

  // --- toolbar / layout actions ---
  $('btnReload').addEventListener('click', () => loadState(true));
  $('btnApply').addEventListener('click', applyConfig);
  $('btnExport').addEventListener('click', exportConfig);
  $('btnImport').addEventListener('click', () => { $('fileImport').value = ''; $('fileImport').click(); });
  $('fileImport').addEventListener('change', (ev) => {
    if (ev.target.files && ev.target.files[0]) importConfig(ev.target.files[0]);
  });
  $('layoutSelect').addEventListener('change', (ev) => {
    if (!config) return;
    config.active_layout = Number(ev.target.value);
    selectedId = null;
    markDirty();
    renderAll();
  });
  $('btnNewLayout').addEventListener('click', () => {
    if (!config) return;
    const layout = {
      id: nextLayoutId(),
      name: 'Layout ' + (config.layouts.length + 1),
      width: 1600,
      height: 900,
      background: '#101214',
      grid: 16,
      snap: true,
      controls: []
    };
    config.layouts.push(layout);
    config.active_layout = layout.id;
    selectedId = null;
    markDirty();
    renderAll();
  });
  $('btnDupLayout').addEventListener('click', () => {
    const source = activeLayout();
    if (!source) return;
    const copy = clone(source);
    copy.id = nextLayoutId();
    copy.name = source.name + ' Copy';
    copy.controls = (copy.controls || []).map((control) => {
      control.id = nextControlId();
      return control;
    });
    config.layouts.push(copy);
    config.active_layout = copy.id;
    selectedId = null;
    markDirty();
    renderAll();
  });
  $('btnRenameLayout').addEventListener('click', () => {
    const layout = activeLayout();
    if (!layout) return;
    const name = window.prompt('Layout name:', layout.name);
    if (!name || !name.trim()) return;
    layout.name = name.trim();
    markDirty();
    renderAll();
  });
  $('btnDelLayout').addEventListener('click', () => {
    if (!config || config.layouts.length <= 1) {
      setStatus('At least one layout is required.');
      return;
    }
    const layout = activeLayout();
    if (!layout) return;
    if (!window.confirm('Delete layout "' + layout.name + '"?')) return;
    config.layouts = config.layouts.filter((l) => l.id !== layout.id);
    config.active_layout = config.layouts[0].id;
    selectedId = null;
    markDirty();
    renderAll();
  });

  // --- palette ---
  for (const button of document.querySelectorAll('[data-add]')) {
    button.addEventListener('click', () => {
      const layout = activeLayout();
      if (!layout) return;
      const control = createControl(button.dataset.add);
      if (!control) return;
      layout.controls.push(control);
      selectedId = control.id;
      markDirty();
      renderAll();
    });
  }

  // --- layout canvas settings ---
  for (const [id, prop, parse] of [
    ['layoutWidth', 'width', (v) => Math.round(Number(v))],
    ['layoutHeight', 'height', (v) => Math.round(Number(v))],
    ['layoutBackground', 'background', (v) => String(v)],
    ['layoutGrid', 'grid', (v) => Math.max(1, Math.round(Number(v)))],
    ['layoutSnap', 'snap', (v) => !!v]
  ]) {
    const el = $(id);
    el.addEventListener(id === 'layoutSnap' || id === 'layoutBackground' ? 'change' : 'input', () => {
      const layout = activeLayout();
      if (!layout) return;
      const value = parse(id === 'layoutSnap' ? el.checked : el.value);
      if (prop === 'width' || prop === 'height') {
        if (!Number.isFinite(value) || value <= 0) return;
      }
      layout[prop] = value;
      markDirty();
      renderAll();
    });
  }

  // --- control property inputs ---
  function updateSelectedFromInput(prop, value) {
    const control = selectedControl();
    if (!control) return;
    control[prop] = value;
    markDirty();
    if (prop === 'label') $('inspectorTitle').textContent = value || 'Control';
    renderCanvas();
  }
  $('propLabel').addEventListener('input', (ev) => updateSelectedFromInput('label', ev.target.value));
  for (const [id, prop] of [['propX', 'x'], ['propY', 'y'], ['propW', 'width'], ['propH', 'height']]) {
    $(id).addEventListener('input', (ev) => {
      const control = selectedControl();
      if (!control) return;
      const value = Math.round(Number(ev.target.value));
      if (!Number.isFinite(value)) return;
      const layout = activeLayout();
      if (prop === 'width') control.width = Math.max(24, Math.min(value, layout ? layout.width : value));
      else if (prop === 'height') control.height = Math.max(24, Math.min(value, layout ? layout.height : value));
      else if (prop === 'x') control.x = Math.max(0, layout ? Math.min(value, layout.width - control.width) : value);
      else control.y = Math.max(0, layout ? Math.min(value, layout.height - control.height) : value);
      markDirty();
      renderCanvas();
    });
  }
  $('propColor').addEventListener('input', (ev) => {
    const control = selectedControl();
    if (!control) return;
    control.color = ev.target.value;
    markDirty();
    renderCanvas();
  });
  $('propValue').addEventListener('input', (ev) => {
    const control = selectedControl();
    if (!control) return;
    const value = Number(ev.target.value);
    if (!Number.isFinite(value)) return;
    const v = Math.max(0, Math.min(1, value));
    if (control.type === 'rotary' || control.type === 'fader_x' || control.type === 'fader_y') {
      const cell = selectedMatrixCell(control);
      if (cell) {
        cell.value = v;
        if (selectedCellIndex === 0) control.value = v;
      }
    } else {
      control.value = v;
    }
    markDirty();
    renderCanvas();
  });
  $('propBipolar').addEventListener('change', (ev) => {
    const control = selectedControl();
    if (!control) return;
    control.bipolar = ev.target.checked;
    markDirty();
  });
  $('propHideLabel').addEventListener('change', (ev) => {
    const control = selectedControl();
    if (!control) return;
    control.hide_label = ev.target.checked;
    markDirty();
    renderCanvas();
  });

  $('btnAddBinding').addEventListener('click', () => {
    const control = selectedControl();
    if (!control) return;
    const first = (serverState.catalog.targets || [])[0];
    const binding = {
      target: first ? first.id : '',
      min: first ? Number(first.min) : 0,
      max: first ? Number(first.max) : 1,
      curve: 'linear'
    };
    if (binding.min === binding.max) binding.max = binding.min + 1;
    selectedCellBindings(control).push(binding);
    markDirty();
    renderBindings(control);
  });

  function bindSliderGridSize() {
    const control = selectedControl();
    if (!control || control.type === 'matrix_button' || control.type === 'piano') return;
    const rows = Math.max(1, Math.min(8, Math.round(Number($('gridRows').value) || 1)));
    const cols = Math.max(1, Math.min(8, Math.round(Number($('gridCols').value) || 1)));
    control.rows = rows;
    control.cols = cols;
    resizeMatrixCells(control, rows, cols);
    selectedCellIndex = Math.max(0, Math.min(rows * cols - 1, selectedCellIndex));
    markDirty();
    renderCanvas();
    updateInspector();
  }
  $('gridRows').addEventListener('change', bindSliderGridSize);
  $('gridCols').addEventListener('change', bindSliderGridSize);
  $('gridCellSelect').addEventListener('change', (ev) => {
    const control = selectedControl();
    if (!control) return;
    selectedCellIndex = Math.max(0, Number(ev.target.value) || 0);
    selectedMatrixCell(control);
    updateInspector();
    renderCanvas();
  });
  $('gridCellLabel').addEventListener('input', (ev) => {
    const control = selectedControl();
    if (!control) return;
    const cell = selectedMatrixCell(control);
    if (!cell) return;
    cell.label = ev.target.value;
    markDirty();
    renderCanvas();
  });

  $('btnDuplicateControl').addEventListener('click', duplicateSelectedControl);
  $('btnDeleteControl').addEventListener('click', deleteSelectedControl);
  function updateMatrixSize() {
    const control = selectedControl();
    if (!control || control.type !== 'matrix_button') return;
    const rows = Math.max(1, Math.min(8, Math.round(Number($('matrixRows').value) || 1)));
    const cols = Math.max(1, Math.min(8, Math.round(Number($('matrixCols').value) || 1)));
    control.rows = rows;
    control.cols = cols;
    resizeMatrixCells(control, rows, cols);
    selectedCellIndex = Math.max(0, Math.min(rows * cols - 1, selectedCellIndex));
    markDirty();
    renderCanvas();
    updateInspector();
  }
  $('matrixRows').addEventListener('change', updateMatrixSize);
  $('matrixCols').addEventListener('change', updateMatrixSize);
  $('matrixCellSelect').addEventListener('change', (ev) => {
    const control = selectedControl();
    if (!control || control.type !== 'matrix_button') return;
    selectedCellIndex = Math.max(0, Number(ev.target.value) || 0);
    selectedMatrixCell(control);
    const cell = selectedMatrixCell(control);
    $('matrixCellLabel').value = cell ? (cell.label || '') : '';
    renderMatrixGrid(control);
    updateMatrixSelection(control);
    renderCanvas();
  });
  $('matrixCellLabel').addEventListener('input', (ev) => {
    const control = selectedControl();
    if (!control || control.type !== 'matrix_button') return;
    const cell = selectedMatrixCell(control);
    if (!cell) return;
    cell.label = ev.target.value;
    markDirty();
    renderCanvas();
  });
  $('btnLearn').addEventListener('click', () => {
    const control = selectedControl();
    if (!control) return;
    const payload = {
      control_id: control.id,
      cell_index: control.type === 'matrix_button' ? 0 : selectedCellIndex
    };
    fetch('/api/learn', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    })
      .then((response) => response.json())
      .then((result) => {
        if (result.ok) $('learnStatus').textContent = 'Listening for hardware MIDI… move a knob or press a pad.';
        else $('learnStatus').textContent = 'Learn failed.';
      })
      .catch(() => { $('learnStatus').textContent = 'Learn failed.'; });
  });

  // --- MIDI / piano property inputs ---
  function updateMidiField(field, value) {
    const control = selectedControl();
    if (!control) return;
    const target = selectedMidiTarget(control) || control;
    target.midi[field] = value;
    if (control.type !== 'matrix_button') {
      if (selectedCellIndex === 0) control.midi = clone(target.midi);
    }
    markDirty();
  }
  $('midiEnabled').addEventListener('change', (ev) => updateMidiField('enabled', ev.target.checked));
  $('midiDevice').addEventListener('change', (ev) => updateMidiField('device', ev.target.value));
  $('midiChannel').addEventListener('change', (ev) => updateMidiField('channel', Number(ev.target.value)));
  $('midiMessage').addEventListener('change', (ev) => updateMidiField('message', ev.target.value));
  $('midiNumber').addEventListener('input', (ev) => {
    const value = Math.max(0, Math.min(127, Math.round(Number(ev.target.value) || 0)));
    updateMidiField('number', value);
  });
  $('midiInvert').addEventListener('change', (ev) => updateMidiField('invert', ev.target.checked));

  function updatePianoField(field, value) {
    const control = selectedControl();
    if (!control) return;
    control.piano[field] = value;
    markDirty();
    renderCanvas();
  }
  $('pianoStart').addEventListener('input', (ev) => {
    const value = Math.max(0, Math.min(127, Math.round(Number(ev.target.value) || 0)));
    updatePianoField('start_note', value);
  });
  $('pianoOctaves').addEventListener('input', (ev) => {
    const value = Math.max(1, Math.min(8, Math.round(Number(ev.target.value) || 1)));
    updatePianoField('octaves', value);
  });
  $('pianoChannel').addEventListener('change', (ev) => updatePianoField('channel', Number(ev.target.value)));
  $('pianoDevice').addEventListener('change', (ev) => updatePianoField('device', ev.target.value));

  $('textContent').addEventListener('input', (ev) => {
    const control = selectedControl();
    if (!control || control.type !== 'text') return;
    control.text = ev.target.value;
    markDirty();
    renderCanvas();
  });
  $('textFontSize').addEventListener('input', (ev) => {
    const control = selectedControl();
    if (!control || control.type !== 'text') return;
    control.font_size = Math.max(6, Math.min(256, Math.round(Number(ev.target.value) || 24)));
    markDirty();
    renderCanvas();
  });
  $('textAlign').addEventListener('change', (ev) => {
    const control = selectedControl();
    if (!control || control.type !== 'text') return;
    control.text_align = ev.target.value;
    markDirty();
    renderCanvas();
  });
  $('textBold').addEventListener('change', (ev) => {
    const control = selectedControl();
    if (!control || control.type !== 'text') return;
    control.bold = ev.target.checked;
    markDirty();
    renderCanvas();
  });

  // --- canvas empty click + keyboard ---
  canvasEl.addEventListener('mousedown', (ev) => {
    if (ev.target === canvasEl) {
      selectedId = null;
      updateInspector();
      renderCanvas();
    }
  });
  document.addEventListener('keydown', (ev) => {
    const tag = (document.activeElement && document.activeElement.tagName) || '';
    if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') return;
    const control = selectedControl();
    if (!control) return;
    const layout = activeLayout();
    if (!layout) return;
    if (ev.key === 'Delete' || ev.key === 'Backspace') {
      ev.preventDefault();
      deleteSelectedControl();
      return;
    }
    if ((ev.ctrlKey || ev.metaKey) && (ev.key === 'd' || ev.key === 'D')) {
      ev.preventDefault();
      duplicateSelectedControl();
      return;
    }
    const step = ev.shiftKey ? Math.max(1, Number(layout.grid) || 1) : 1;
    let dx = 0, dy = 0;
    if (ev.key === 'ArrowLeft') dx = -step;
    else if (ev.key === 'ArrowRight') dx = step;
    else if (ev.key === 'ArrowUp') dy = -step;
    else if (ev.key === 'ArrowDown') dy = step;
    if (dx || dy) {
      ev.preventDefault();
      control.x = Math.max(0, Math.min(layout.width - control.width, control.x + dx));
      control.y = Math.max(0, Math.min(layout.height - control.height, control.y + dy));
      markDirty();
      renderCanvas();
      $('propX').value = Math.round(control.x);
      $('propY').value = Math.round(control.y);
    }
  });

  window.addEventListener('resize', () => {
    if (!config) return;
    updateCanvasScale();
    renderCanvas();
  });

  loadState(true);
  setInterval(pollState, 1200);
})();
