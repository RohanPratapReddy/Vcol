# host.rb: the host for libraries in Ruby (.dmp/design/addon-libraries.md). `vcol addon attach NAME --ruby DIR` lays it beside a copy of the library and functions.json and
# registers the folder as an add-on; Vcol starts it behind its locks. It speaks the messages of addon-functions.md section 6.
# Ruby says no types: every function needs a word of the user ("call": "Pricing.scale"); found by itself are the names and inputs (Method#parameters), shown by `look`.
require 'json'

HERE = __dir__
$LOAD_PATH.unshift(File.join(HERE, 'lib'))
HELLO, CALL, DESCRIPTION, IS, REFUSED, COLUMNS, FAILED = 1, 8, 64, 65, 67, 73, 74
T = { 'number' => 1, 'whole' => 2, 'decimal' => 3, 'text' => 4, 'yesno' => 5, 'date' => 6, 'time' => 7, 'bytes' => 8 }.freeze
SIZE = { 1 => 8, 2 => 8, 6 => 8, 7 => 8, 3 => 16, 5 => 1 }.freeze
KIND = { 'row' => 1, 'all' => 2, 'list' => 3 }.freeze
FNS = []

def parse_type(s)
  s = s.to_s.strip
  if s.start_with?('list of ')
    k = T[s[8..].strip]
    raise ArgumentError, "a list of #{s[8..]} is not possible yet" unless [1, 2, 5, 6, 7].include?(k)
    return [9, k]
  end
  return [3, (s[7..].delete('() ').then { |p| p.empty? ? 2 : Integer(p) })] if s.start_with?('decimal')
  raise ArgumentError, "'#{s}' is no type" unless T.key?(s)
  [T[s], 0]
end
def u8(v) = [v].pack('C')
def u16(v) = [v].pack('v')
def u32(v) = [v].pack('V')
def text(s) = (b = s.to_s.b; u32(b.bytesize) + b)

def describe(cfg)
  o = u32(2) + text(cfg['addon']) + text(cfg['version'] || '1') + text(cfg['licence'] || '') + u32(0) + u32(0) + u32(0) + text('') + u32(FNS.size)
  FNS.each do |f|
    o << text(f[:name]) << u32(f[:in].size)
    f[:in].each { |i| o << text(i[:name]) << u8(i[:t][0]) << u8(i[:t][1]) << u8(i[:def] ? 1 : 0) << text(i[:def] || '') << u8(i[:rep] ? 1 : 0) << u8(0) << text('') }
    o << u8(f[:out][0]) << u8(f[:out][1]) << u8(1) << u8(f[:kind]) << u8(f[:same] ? 1 : 0) << text('')
  end
  o
end
def send_msg(kind, body)
  at = 0
  loop do
    n = [body.bytesize - at, 1 << 20].min
    more = at + n < body.bytesize
    $stdout.write(u8(kind | (more ? 128 : 0)) + "\0\0\0".b + u32(n) + body.byteslice(at, n))
    at += n
    break unless more
  end
  $stdout.flush
end
def read_msg
  body = ''.b
  loop do
    h = $stdin.read(8)
    return nil if h.nil? || h.bytesize < 8
    n = h.byteslice(4, 4).unpack1('V')
    body << ($stdin.read(n) || ''.b)
    return [h.getbyte(0) & 127, body] if (h.getbyte(0) & 128).zero?
  end
end
def read_cols(b, count)
  at = 0
  Array.new(count) do
    kind, flags, inner, _z, rows = b.byteslice(at, 8).unpack('CCCCV'); at += 8
    blank = nil
    if flags & 1 == 1 then blank = b.byteslice(at, (rows + 7) / 8); at += (rows + 7) / 8 end
    s = SIZE[kind]
    v = if s
          r = Array.new(rows) do |k|
            p = at + s * k
            case kind
            when 1 then b.byteslice(p, 8).unpack1('E')
            when 2 then b.byteslice(p, 8).unpack1('q<')
            when 6 then Time.at(b.byteslice(p, 8).unpack1('q<') * 86_400).utc.to_date rescue b.byteslice(p, 8).unpack1('q<')
            when 7 then Time.at(0, b.byteslice(p, 8).unpack1('q<'), :usec).utc
            when 5 then b.getbyte(p) != 0
            else lo, hi = b.byteslice(p, 16).unpack('Q<q<'); (hi << 64 | lo).to_r / (10**inner)
            end
          end
          at += s * rows
          r
        else
          offs = b.byteslice(at, 4 * (rows + 1)).unpack('V*'); at += 4 * (rows + 1)
          body = b.byteslice(at, offs[-1]); at += offs[-1]
          Array.new(rows) do |k|
            piece = body.byteslice(offs[k], offs[k + 1] - offs[k])
            kind == 4 ? piece.force_encoding('UTF-8') : kind == 9 ? piece.unpack(inner == 1 ? 'E*' : inner == 5 ? 'C*' : 'q<*') : piece
          end
        end
    blank&.then { |bl| rows.times { |r| v[r] = nil if (bl.getbyte(r / 8) >> (r % 8)) & 1 == 1 } }
    v
  end
end
def write_col(t, vals)
  kind, inner = t
  blank = Array.new((vals.size + 7) / 8, 0); any = false; data = ''.b; offs = [0]; body = ''.b
  vals.each_with_index do |v, r|
    if v.nil? then blank[r / 8] |= 1 << (r % 8); any = true end
    if (s = SIZE[kind])
      data << (v.nil? ? "\0".b * s : case kind
                                    when 1 then [Float(v)].pack('E')
                                    when 2 then raise(ArgumentError, "#{v} is no whole number") unless v.is_a?(Integer); [v].pack('q<')
                                    when 6 then [(v.to_time.to_i / 86_400)].pack('q<')
                                    when 7 then [v.to_i * 1_000_000 + v.usec].pack('q<')
                                    when 5 then u8(v ? 1 : 0)
                                    else x = (v.to_r * 10**inner).to_i; [x & ((1 << 64) - 1), x >> 64].pack('Q<q<')
                                    end)
    else
      piece = v.nil? ? ''.b : kind == 4 ? v.to_s.b : kind == 9 ? v.pack(inner == 1 ? 'E*' : inner == 5 ? 'C*' : 'q<*') : v.to_s.b
      body << piece; offs << offs[-1] + piece.bytesize
    end
  end
  u8(kind) + u8(any ? 1 : 0) + u8(inner) + u8(0) + u32(vals.size) + (any ? blank.pack('C*') : ''.b) + (SIZE[kind] ? data : offs.pack('V*') + body)
end

cfg = JSON.parse(File.read(File.join(HERE, 'functions.json')))
words = (cfg['func'] || []).select { |w| w.is_a?(Hash) && w['call'] }.to_h { |w| [w['call'], w] }
ready = []; word = []; never = []; seen = {}
(cfg['modules'] || []).each do |m|
  begin
    require m
  rescue Exception => e # rubocop:disable Lint/RescueException: whatever stops it, the user sees it
    never << { call: m, why: "it cannot be loaded: #{e.class}: #{e.message[0, 160]}" }
    next
  end
  owner = Object.const_get(m.split('/').last.split('_').map(&:capitalize).join) rescue nil
  next unless owner
  owner.singleton_methods(false).each do |n|
    call = "#{owner.name}.#{n}"; seen[call] = true
    meth = owner.method(n); w = words[call]
    if w
      next if w['on'] == false
      begin
        FNS << { name: (w['name'] || n.to_s).upcase, call: meth, in: (w['in'] || []).map { |i| { name: i['name'], t: parse_type(i['type']), def: i['default']&.to_s, rep: !!i['repeated'] } }, out: parse_type(w['out']), kind: KIND[w['kind'] || 'row'], same: !!w['same'] }
        ready << { call: call, name: (w['name'] || n.to_s).upcase, from: 'word' }
      rescue ArgumentError => e
        word << { call: call, why: "the word for it is wrong: #{e.message}" }
      end
    else
      word << { call: call, why: "Ruby says no types: give them (inputs: #{meth.parameters.map { |p| p[1] }.join(', ')})" }
    end
  end
end
words.each_key { |c| never << { call: c, why: 'there is a word for it, and the library has no such function' } unless seen[c] }

case ARGV[0]
when 'look' then $stdout.write(JSON.generate({ ready: ready, word: word, not: never }))
when 'describe'
  if FNS.empty? then warn 'no function is ready: vcol addon look'; exit 1 end
  $stdout.binmode; send_msg(DESCRIPTION, describe(cfg))
when 'check' then exit 0
when 'serve'
  $stdout.binmode; $stdin.binmode; about = describe(cfg); pieces = nil
  while (m = read_msg)
    kind, b = m
    if kind == HELLO then send_msg(IS, about); next end
    if kind != CALL then send_msg(REFUSED, u8(1) + text('this add-on has only functions')); next end
    index, rows, count, more = b.unpack('VVvC')
    f = FNS[index]; cols = read_cols(b.byteslice(12, b.bytesize - 12), count)
    if f[:kind] != 1
      pieces = pieces ? pieces.each_with_index.map { |p, k| p + cols[k] } : cols
      next if more == 1
      cols = pieces; pieces = nil
    end
    begin
      out = if f[:kind] == 1
              Array.new(rows) do |r|
                f[:call].call(*cols.map { |c| c[r] })
              rescue StandardError => e
                send_msg(FAILED, u32(r) + text("#{e.class}: #{e.message}"[0, 200])); nil
              end
            else
              v = f[:call].call(*cols); f[:kind] == 2 ? [v] : v.to_a
            end
      send_msg(COLUMNS, u16(1) + write_col(f[:out], out))
    rescue StandardError => e
      send_msg(FAILED, u32(0xffffffff) + text("#{e.class}: #{e.message}"[0, 200]))
    end
  end
else warn 'this is a host of Vcol for libraries in Ruby'; exit 2
end
