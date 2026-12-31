# host.rb: the host for libraries in Ruby (.dmp/design/addon-libraries.md). `vcol addon attach NAME --ruby DIR` lays it beside a copy of the library and functions.json and
# registers the folder as an add-on; Vcol starts it behind its locks. It speaks the messages of addon-functions.md section 6.
# Ruby says no types: every function needs a word of the user ("call": "Pricing.scale"); found by itself are the names and inputs (Method#parameters), shown by `look`.
require 'json'
require 'date'

# the messages keep the standard input and output for themselves: what a library prints goes to the standard error, which Vcol notes, and what it reads is empty
TO_VCOL = $stdout.dup.binmode
FROM_VCOL = $stdin.dup.binmode
$stdout.reopen($stderr)
IO.pipe.then { |r, w| w.close; $stdin.reopen(r); r.close }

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
    TO_VCOL.write(u8(kind | (more ? 128 : 0)) + "\0\0\0".b + u32(n) + body.byteslice(at, n))
    at += n
    break unless more
  end
  TO_VCOL.flush
end
def read_msg
  body = ''.b
  loop do
    h = FROM_VCOL.read(8)
    return nil if h.nil? || h.bytesize < 8
    n = h.byteslice(4, 4).unpack1('V')
    body << (FROM_VCOL.read(n) || ''.b)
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
            when 6 then Date.jd(b.byteslice(p, 8).unpack1('q<') + 2_440_588)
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
            kind == 4 ? piece.force_encoding('UTF-8') : kind == 9 ? piece.unpack(inner == 1 ? 'E*' : inner == 5 ? 'C*' : 'q<*').then { |l| inner == 5 ? l.map { |x| x != 0 } : l } : piece
          end
        end
    blank&.then { |bl| rows.times { |r| v[r] = nil if (bl.getbyte(r / 8) >> (r % 8)) & 1 == 1 } }
    v
  end
end
def said(e) = "#{e.class}: #{e.message.to_s.dup.force_encoding('UTF-8').scrub('?')}"[0, 200]
def whole(v)
  raise ArgumentError, "#{v.inspect} is no whole number" unless v.is_a?(Integer)
  raise RangeError, "#{v} is too large for a whole number of 64 bits" unless v.between?(-(1 << 63), (1 << 63) - 1)
  [v].pack('q<')
end
# one value as bytes; what does not fit its type is an error of its row, nothing is rounded in silence
def encode(t, v)
  kind, inner = t
  case kind
  when 1 then raise(ArgumentError, "#{v.class} where a number was described") unless v.is_a?(Numeric); [Float(v)].pack('E')
  when 2 then whole(v)
  when 3
    raise ArgumentError, "#{v.class} where a decimal was described" unless v.is_a?(Numeric)
    x = v.to_r * 10**inner; n = x.round
    raise ArgumentError, "#{v} has more than #{inner} places" if n != x && !v.is_a?(Float) # a Float has no places of its own: it is rounded to those described
    raise RangeError, "#{v} is too large" unless n.between?(-(1 << 127), (1 << 127) - 1)
    [n & ((1 << 64) - 1), n >> 64].pack('Q<q<')
  when 4 then raise(ArgumentError, "#{v.class} where a text was described") unless v.is_a?(String) || v.is_a?(Symbol); s = v.to_s.encode('UTF-8'); raise(ArgumentError, 'a text that is not UTF-8') unless s.valid_encoding?; s.b
  when 5 then raise(ArgumentError, "#{v.class} where yes or no was described") unless [true, false].include?(v); u8(v ? 1 : 0)
  when 6 then raise(ArgumentError, "#{v.class} where a date was described") unless v.instance_of?(Date); whole(v.jd - 2_440_588)
  when 7 then v = v.to_time; whole((v.to_r * 1_000_000).floor)
  when 9 then v.to_a.map { |x| encode([[1, 5].include?(inner) ? inner : 2, 0], x) }.join.b
  else raise(ArgumentError, "#{v.class} where bytes were described") unless v.is_a?(String); v.b
  end
end
def packed(t, v) = v.nil? ? nil : encode(t, v)
def write_col(t, vals) # vals: what packed gave
  kind, inner = t
  blank = Array.new((vals.size + 7) / 8, 0); any = false; offs = [0]; body = ''.b; none = "\0".b * (SIZE[kind] || 0)
  vals.each_with_index do |v, r|
    if v.nil? then blank[r / 8] |= 1 << (r % 8); any = true end
    body << (v || none); offs << body.bytesize
  end
  u8(kind) + u8(any ? 1 : 0) + u8(inner) + u8(0) + u32(vals.size) + (any ? blank.pack('C*') : ''.b) + (SIZE[kind] ? ''.b : offs.pack('V*')) + body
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
  wanted = m.split('/').last.split('_').map(&:capitalize).join
  owner = Object.constants.find { |c| c.to_s.casecmp?(wanted) }&.then { |c| Object.const_get(c) } # Pricing, or TaxRates for tax_rates.rb, or HTTPTools for http_tools.rb
  unless owner.is_a?(Module)
    never << { call: m, why: "it has no module #{wanted}: the functions of a file are found in the module with its name" }
    next
  end
  owner.singleton_methods(false).each do |n|
    call = "#{owner.name}.#{n}"; seen[call] = true
    meth = owner.method(n); w = words[call]
    if w
      next if w['on'] == false
      begin
        FNS << { name: (w['name'] || n.to_s).upcase, call: meth, in: (w['in'] || []).map { |i| { name: i['name'], t: parse_type(i['type']), def: i['default'].nil? ? nil : i['default'].is_a?(String) ? i['default'] : JSON.generate(i['default']), rep: !!i['repeated'] } }, out: parse_type(w['out']), kind: KIND[w['kind'] || 'row'], same: !!w['same'] }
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
when 'look' then TO_VCOL.write(JSON.generate({ ready: ready, word: word, not: never })); TO_VCOL.flush
when 'describe'
  if FNS.empty? then warn 'no function is ready: vcol addon look'; exit 1 end
  send_msg(DESCRIPTION, describe(cfg))
when 'check' then exit 0
when 'serve'
  about = describe(cfg); pieces = nil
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
                args = cols.map { |c| c[r] }
                args.pop while !args.empty? && args[-1].nil? && f[:in][args.size - 1]&.fetch(:def) == 'null' # left out: the default of the library counts
                packed(f[:out], f[:call].call(*args))
              rescue Exception => e # rubocop:disable Lint/RescueException: also exit and an endless recursion are the error of this row
                send_msg(FAILED, u32(r) + text(said(e))); nil
              end
            else
              v = f[:call].call(*cols); (f[:kind] == 2 ? [v] : v.to_a).map { |x| packed(f[:out], x) }
            end
      send_msg(COLUMNS, u16(1) + write_col(f[:out], out))
    rescue Exception => e # rubocop:disable Lint/RescueException
      send_msg(FAILED, u32(0xffffffff) + text(said(e)))
    end
  end
else warn 'this is a host of Vcol for libraries in Ruby'; exit 2
end
